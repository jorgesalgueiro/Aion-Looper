// Run only against aion_mouse_host, never against a hardware Standalone session.
// No snapshot fixtures: all PCM, state transitions and acknowledgements are real.
const assert = require('node:assert/strict');
const delay = ms => new Promise(r => setTimeout(r, ms));
let socket;
(async () => {
    let target;
    for (let n=0;n<100;++n) {
        try { target=(await (await fetch('http://127.0.0.1:9235/json')).json()).find(t=>t.type==='page'&&t.url.includes('juce.backend')); } catch {}
        if(target)break;await delay(150);
    }
    assert(target,'Start the synthetic mouse host on CDP port 9235');
    const ws=socket=new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((r,j)=>{ws.addEventListener('open',r,{once:true});ws.addEventListener('error',j,{once:true});});
    let seq=0,acceptClear=false;const pending=new Map(),runtimeErrors=[],clearDialogs=[];
    ws.addEventListener('message',e=>{const reply=JSON.parse(e.data);if(reply.method==='Runtime.exceptionThrown')runtimeErrors.push(reply.params.exceptionDetails);if(reply.method==='Page.javascriptDialogOpening'){clearDialogs.push(reply.params.message);call('Page.handleJavaScriptDialog',{accept:acceptClear}).catch(error=>runtimeErrors.push(error.message));}pending.get(reply.id)?.(reply);});
    const call=(method,params={})=>new Promise((resolve,reject)=>{
        const id=++seq,timer=setTimeout(()=>{pending.delete(id);reject(Error('CDP timeout: '+method));},10000);
        pending.set(id,reply=>{clearTimeout(timer);pending.delete(id);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});
        ws.send(JSON.stringify({id,method,params}));
    });
    const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
    const snapshot=()=>evaluate(`AionNative.request({operation:'snapshot'})`);
    const pcmDirectory=require('node:path').resolve(__dirname,`../build/windows/Release/wav-export-${process.argv[2]||64}`);
    const readPcm=()=>{try{return JSON.parse(require('node:fs').readFileSync(require('node:path').join(pcmDirectory,'pcm-evidence.json'),'utf8'));}catch{return null;}};
    const testRun=process.env.AION_MOUSE_TEST_RUN;assert(testRun,'Run through tools/TestMouseWorkflow.ps1 for owned-host evidence');
    const readNavigation=()=>{let value;try{value=JSON.parse(require('node:fs').readFileSync(require('node:path').join(pcmDirectory,'navigation-evidence.json'),'utf8'));}catch{return null;}assert.equal(value.testRun,testRun,'Navigation evidence belongs to this test host');return value;};
    const waitNavigation=async(predicate,label)=>{const end=Date.now()+7000;let evidence;while(Date.now()<end){evidence=readNavigation();if(evidence&&predicate(evidence))return evidence;await delay(10);}assert.fail(label+': '+JSON.stringify(evidence));};
    const waitPcm=async(predicate,label)=>{const end=Date.now()+7000;let evidence;while(Date.now()<end){evidence=readPcm();if(evidence&&predicate(evidence))return evidence;await delay(5);}assert.fail(label+': '+JSON.stringify(evidence));};
    const wait=async (predicate,label,timeout=7000)=>{const end=Date.now()+timeout;let value;while(Date.now()<end){value=await snapshot();if(predicate(value)){await delay(100);return value;}await delay(35);}assert.fail(label+': '+JSON.stringify(value));};
    const state=(wanted,id=0)=>wait(s=>s.tracks[id].state===wanted,`Loop ${id+1} -> ${wanted}`);
    const click=async (selector,{outside=false,hold=20}={})=>{
        const rect=await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing target '+${JSON.stringify(selector)}+'; document='+location.href+'; ready='+document.readyState+'; native='+!!document.getElementById('native-stop-all')+'; loop='+!!document.getElementById('loop-0')+'; buttons='+JSON.stringify([...document.querySelectorAll('#loop-0 button')].map(b=>[b.id,b.textContent.trim().slice(0,12)]))+'; errors='+JSON.stringify(window.mouseErrors)+'; body='+document.body.innerText.slice(0,200));e.scrollIntoView({block:'center',inline:${JSON.stringify(selector.startsWith('#live_mm_')?'center':'nearest')},behavior:'instant'});const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
        assert(!rect.disabled&&rect.hit,'Mouse target blocked: '+selector+' '+JSON.stringify(rect));
        // Queue ordered input before waiting for CDP acknowledgements: response
        // latency must not turn a requested short click into a >=600ms hold.
        const input=[call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1})];
        await delay(hold);
        if(outside)input.push(call('Input.dispatchMouseEvent',{type:'mouseMoved',x:1190,y:790,button:'left',buttons:1}));
        input.push(call('Input.dispatchMouseEvent',{type:'mouseReleased',x:outside?1190:rect.x,y:outside?790:rect.y,button:'left',clickCount:1}));
        await Promise.all(input);
    };
    const pauseDispatch=()=>evaluate(`window.savedHoldPump=AionCommandQueue.prototype.pump;window.pauseHoldQueue=true;AionCommandQueue.prototype.pump=function(){window.pausedHoldQueue=this;if(window.pauseHoldQueue)return;return window.savedHoldPump.call(this);};`);
    const resumeDispatch=()=>evaluate(`(async()=>{const queue=window.pausedHoldQueue,pump=window.savedHoldPump;AionCommandQueue.prototype.pump=pump;delete window.pauseHoldQueue;delete window.pausedHoldQueue;delete window.savedHoldPump;await pump.call(queue);})()`);
    const parameter=async (selector,value)=>{
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    };
    const mode=async value=>{await click(`label:has(input[name=syncMode][value=${value}])`);await wait(s=>s.syncMode===['off','static','dynamic'].indexOf(value),'sync mode '+value);};
    // Non-loop settings owners (for example Delay) have their own native request
    // counter, so callers may select it; every existing caller keeps lastRequestId.
    // A shared request-id space can make an owner's first allocation jump, so
    // `changed` defaults to the strict one-step check but may require an increase;
    // the no-duplicate check below still runs for every caller.
    const exactlyOne=async (gesture,label,paired=false,counter=s=>s.lastRequestId,changed=(before,after)=>after===before+1)=>{const before=await snapshot();await gesture();const after=await wait(s=>counter(s)>counter(before),label);assert(changed(counter(before),counter(after)),label);assert(!after.rejected,label+' rejected');if(!paired){await delay(160);assert.equal(counter(await snapshot()),counter(after),label+' duplicated');}return after;};
    const timely=async(predicate,label,read=snapshot)=>{const end=Date.now()+7000;let s;while(Date.now()<end){s=await read();if(predicate(s))return s;await delay(5);}assert.fail(label+': '+JSON.stringify({frame:s.frame,state:s.tracks[0].state,deadline:s.tracks[0].scheduledFrame,ready:s.tracks[0].queuedSourceReady}));};
    const pendingStopDisplay=async()=>{
        const before=await timely(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early pending-stop display phase');
        await click('#loop-action-0');
        const pendingStop=await timely(s=>s.tracks[0].state==='stopping'&&s.symbol==='[.]'&&s.label==='STOPPING','Actual queued STOP and rendered pending symbol',()=>evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {...s,symbol:document.getElementById('loop-state-symbol-0').textContent,label:document.getElementById('loop-state-text-0').textContent};})()`));
        assert.equal(pendingStop.lastRequestId,before.lastRequestId+1,'Queue static stop sends exactly one command');assert(!pendingStop.rejected);
        assert.equal(pendingStop.tracks[0].waveformId,before.tracks[0].waveformId);
        assert(pendingStop.outputPeak>0.02,'Queued stop still produces captured PCM: '+JSON.stringify({frame:pendingStop.frame,deadline:pendingStop.tracks[0].scheduledFrame,peak:pendingStop.outputPeak}));
        await click('#loop-action-0');const stopped=await timely(s=>s.tracks[0].state==='stopped','Immediate second STOP');
        assert.equal(stopped.lastRequestId,pendingStop.lastRequestId+1);assert(!stopped.rejected);
        await delay(160);assert.equal((await snapshot()).lastRequestId,stopped.lastRequestId,'STOP gestures never duplicate');
        await wait(s=>s.tracks[0].state==='stopped','Stopped display settles');
        assert.equal(await evaluate(`document.getElementById('loop-state-symbol-0').textContent`),'[S]','Only completed STOP shows stopped');
        assert.equal(await evaluate(`document.getElementById('loop-extra-info-0').textContent`),' (2.0s)','Original duration spacing');
        assert.equal(stopped.tracks[0].length,before.tracks[0].length);assert.equal(stopped.tracks[0].undoCount,before.tracks[0].undoCount);
        console.log('PASS: real queued STOP [.] / completed STOP [S], original duration text, nonzero PCM and clip/history retained');
    };
    const earlySpeed=async()=>{
        // This is a two-second real audio deadline. Do not spend it in the
        // generic helpers' post-observation/duplicate-check sleeps. Check the
        // same request counts after dispatch, retaining the queued PCM checks.
        await exactlyOne(()=>click('#native-stop-all'),'Stop static playback');await state('stopped');
        const phase=await timely(s=>s.gridPosition>0.03&&s.gridPosition<0.15,'Early speed grid phase');
        await click('#loop-action-0');
        const queued=await timely(s=>s.tracks[0].state==='queued','Queue source for early speed');
        assert.equal(queued.lastRequestId,phase.lastRequestId+1);assert(!queued.rejected);
        require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'early-source-start'),'1');
        const speedSource=await timely(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady,'Actual early speed source admission');
        await evaluate(`(()=>{const e=document.getElementById('loop-speed-slider-0');e.scrollIntoView({block:'center',behavior:'instant'});e.focus();})()`);
        await Promise.all([call('Input.dispatchKeyEvent',{type:'rawKeyDown',key:'Home',code:'Home',windowsVirtualKeyCode:36,nativeVirtualKeyCode:36}),call('Input.dispatchKeyEvent',{type:'keyUp',key:'Home',code:'Home',windowsVirtualKeyCode:36,nativeVirtualKeyCode:36})]);
        const speedEdited=await timely(s=>s.tracks[0].playbackRate===.25,'Early speed quarter-rate accepted');
        assert.equal(speedEdited.lastRequestId,queued.lastRequestId+1,'Early speed trusted range key sends one shared command');assert(!speedEdited.rejected);
        console.log('Early speed deadline evidence',JSON.stringify({queuedFrame:speedSource.frame,deadline:speedSource.tracks[0].scheduledFrame,observedFrame:speedEdited.frame,state:speedEdited.tracks[0].state,rate:speedEdited.tracks[0].playbackRate}));
        assert.equal(speedEdited.tracks[0].state,'queued');assert.equal(speedEdited.outputPeak,0);
        for(const field of ['length','waveformId','undoCount','redoCount','scheduledFrame'])assert.equal(speedEdited.tracks[0][field],speedSource.tracks[0][field],'Early speed preserves '+field);
        await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>0.02,'Edited future source produces PCM at original grid');
        assert.equal((await snapshot()).lastRequestId,speedEdited.lastRequestId,'Queue and speed gestures never duplicate');
        await exactlyOne(()=>click('#loop-0 button[title="1x"]'),'Restore original speed button');await wait(s=>s.tracks[0].playbackRate===1,'Early speed reset');
        await exactlyOne(()=>click('#native-stop-all'),'Stop early speed source');await state('stopped');
        console.log('PASS: early-source trusted speed key, unchanged source/clip/deadline, pre-grid silence and audible retained grid at '+process.argv[2]);
    };
    const earlyRetrigger=async()=>{
        const phase=await timely(s=>s.gridPosition>0.03&&s.gridPosition<0.15,'Early RTRG grid phase');
        await click('#loop-action-0');const queued=await timely(s=>s.tracks[0].state==='queued','Queue source for early RTRG');
        assert.equal(queued.lastRequestId,phase.lastRequestId+1);assert(!queued.rejected);
        // Accepted 9 November unborn-source RTRG starts a fresh immediate graph.
        // Keep readiness coverage; that state no longer disables the original button.
        assert(!queued.tracks[0].queuedSourceReady,'Queued source is still unconstructed before explicit callback');
        assert(await evaluate(`!document.querySelector('#loop-0 button[title="RTRG"]').disabled`),'Original RTRG admits an unborn queued source');
        require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'early-source-start'),'1');
        const ready=await timely(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady,'Actual graph callback exposes RTRG readiness');
        assert(await evaluate(`!document.querySelector('#loop-0 button[title="RTRG"]').disabled`),'Validated queued source enables original RTRG button');
        await click('#loop-0 button[title="RTRG"]');
        const earlyRtrg=await timely(s=>s.tracks[0].state==='playing'&&!s.tracks[0].phaseApplyFrame&&!s.tracks[0].scheduledFrame,'Early 5ms RTRG replaces future source');
        assert.equal(earlyRtrg.lastRequestId,queued.lastRequestId+1,'Early RTRG pointer sends one shared command');
        console.log('Early RTRG deadline evidence',JSON.stringify({queuedFrame:queued.frame,readyFrame:ready.frame,deadline:ready.tracks[0].scheduledFrame,observedFrame:earlyRtrg.frame,peak:earlyRtrg.outputPeak}));
        assert.equal(earlyRtrg.outputPeak,0,'Replacement remains silent before original grid');assert(!earlyRtrg.rejected);
        await wait(s=>s.outputPeak>0.02,'Early RTRG source opens at retained grid');
        assert.equal((await snapshot()).lastRequestId,earlyRtrg.lastRequestId,'Queue and RTRG gestures never duplicate');
        await exactlyOne(()=>click('#native-stop-all'),'Stop early RTRG');await state('stopped');
        console.log('PASS: real early-source RTRG readiness, trusted pointer command, silent pre-grid replacement and audible retained grid at '+process.argv[2]);
    };
    await call('Runtime.enable');await call('Page.enable');
    await call('Emulation.setFocusEmulationEnabled',{enabled:true});
    await call('Page.bringToFront'); // Activate the owned WebView before compositor-routed wheel input.
    const expectedMainTabs=['LOOP TRACKS','DRONE SYNTH','SONG TRACKER','LIVE PERFORMANCE','INPUTS & PLUGINS'];
    const pageReadyOk=value=>!!value&&value.native&&value.tabs===5&&JSON.stringify(value.tabLabels)===JSON.stringify(expectedMainTabs)&&value.inputsPluginsTab&&value.loops===20&&value.samplers===10;
    let pageReady=null;
    for(let n=0;n<300;++n){
        try{
            pageReady=await evaluate(`(()=>{const buttons=[...document.querySelectorAll('.main-tab-btn')];const inputsPluginsTab=document.getElementById('native-main-tab-inputs-plugins');return {native:typeof window.AionNative?.request==='function',tabs:buttons.length,tabLabels:buttons.map(button=>button.textContent.trim()),inputsPluginsTab:!!inputsPluginsTab&&inputsPluginsTab.classList.contains('main-tab-btn'),loops:document.querySelectorAll('#loopContainer > div').length,samplers:document.querySelectorAll('#samplers-content .sampler-track').length,url:location.href,ready:document.readyState};})()`);
            if(pageReadyOk(pageReady))break;
        }catch{pageReady=null;}
        await delay(100);
    }
    assert(pageReadyOk(pageReady),'Real WebView2 page did not become ready: '+JSON.stringify(pageReady));
    await wait(s=>s.audioReady&&s.inputAvailable&&s.inputPeak>0.1,'Synthetic native input active');
    await evaluate(`window.mouseErrors=[];window.addEventListener('error',e=>window.mouseErrors.push(e.message));document.documentElement.style.scrollBehavior='auto'`);
    // Dedicated header ? manual page at 64/128 with real WebView2 pointer/keyboard.
    {
      const manualState=s=>({tracks:s.tracks.map(t=>[t.state,t.length,t.waveformId,t.undoCount,t.redoCount,t.muted,t.solo,t.name,t.signalChain]),drones:(s.drones||[]).map(d=>[d.id,d.state,d.name,d.signalChain,d.muted,d.solo]),samplers:(s.samplers||[]).map(x=>[x.id,x.state,x.hasClip,x.clipId,x.name,x.signalChain]),generation:s.generation,audioReady:s.audioReady,lastRequestId:s.lastRequestId,frame:s.frame});
      const beforeState=manualState(await snapshot());
      await evaluate(`document.documentElement.style.scrollBehavior='auto'`);
      const openPoint=await evaluate(`(()=>{const e=document.getElementById('native-manual-open');window.scrollTo({left:0,top:0,behavior:'instant'});const r=e.getBoundingClientRect();const target=Math.min(40,Math.max(0,Math.floor(r.bottom-16)));window.scrollTo({left:0,top:target,behavior:'instant'});const rr=e.getBoundingClientRect();return {x:rr.x+rr.width/2,y:rr.y+rr.height/2,scrollY:window.scrollY,visible:rr.top>=0&&rr.bottom<=innerHeight,hit:e.contains(document.elementFromPoint(rr.x+rr.width/2,rr.y+rr.height/2)),disabled:!!e.disabled};})()`);
      assert(!openPoint.disabled&&openPoint.visible&&openPoint.hit,'header ? button hit-testable before manual page open: '+JSON.stringify(openPoint));
      const mouseClick=async(x,y)=>{await call('Input.dispatchMouseEvent',{type:'mouseMoved',x,y});await call('Input.dispatchMouseEvent',{type:'mousePressed',x,y,button:'left',clickCount:1});await delay(20);await call('Input.dispatchMouseEvent',{type:'mouseReleased',x,y,button:'left',clickCount:1});};
      const waitDom=async(expression,label,attempts=120)=>{for(let n=0;n<attempts;n++){if(await evaluate(expression))return;await delay(50);}assert.fail('Timed out: '+label);};
      await mouseClick(openPoint.x,openPoint.y);
      await waitDom(`document.body.classList.contains('aion-manual-page-open')&&!document.getElementById('native-manual-page').hidden&&document.getElementById('manual-en').getBoundingClientRect().height>0&&document.getElementById('main').getBoundingClientRect().height===0`,'dedicated manual page visible');
      const opened=await evaluate(`(()=>{const page=document.getElementById('native-manual-page'),section=document.getElementById('part5'),open=document.getElementById('native-manual-open');return {scrollY:window.scrollY,pageVisible:page.getBoundingClientRect().height>0,perfHidden:document.getElementById('main').getBoundingClientRect().height===0&&document.querySelector('.sticky-top').getBoundingClientRect().height===0,section:!!section&&page.contains(section)&&!document.getElementById('main').contains(section),tabs:[...document.querySelectorAll('.manual-tab-btn')].map(b=>b.textContent.trim()),contents:['en','es','pt'].map(l=>document.getElementById('manual-'+l).textContent.length),hotkeys:['manual-hotkeys-list','manual-hotkeys-list-es','manual-hotkeys-list-pt'].every(id=>!!document.getElementById(id)),activeId:document.activeElement?.id||'',expanded:open.getAttribute('aria-expanded')};})()`);
      assert(opened.pageVisible&&opened.perfHidden&&opened.section&&opened.expanded==='true'&&opened.activeId==='native-manual-back','manual page owns the view and return focus: '+JSON.stringify(opened));
      assert.deepEqual(opened.tabs,['English','Español','Português'],'manual language tabs preserved');
      assert(opened.contents.every(length=>length>1000)&&opened.hotkeys,'manual EN/ES/PT content and hotkey list IDs preserved');
      assert.equal(opened.scrollY,0,'manual page opens at its own top');
      const esPoint=await evaluate(`(()=>{const e=document.querySelectorAll('.manual-tab-btn')[1],r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),disabled:!!e.disabled};})()`);
      assert(!esPoint.disabled&&esPoint.hit,'Spanish manual tab hit-testable');
      await mouseClick(esPoint.x,esPoint.y);
      await waitDom(`document.getElementById('manual-es').classList.contains('active')&&document.getElementById('manual-es').getBoundingClientRect().height>0&&!document.getElementById('manual-en').getBoundingClientRect().height`,'Spanish manual tab via pointer');
      assert(await evaluate(`document.getElementById('manual-es').textContent.includes('Manual Completo')&&!!document.getElementById('manual-hotkeys-list-es')`),'Spanish manual content/hotkeys present');
      assert.equal(await evaluate(`(()=>{const b=document.querySelectorAll('.manual-tab-btn')[2];b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Portuguese manual tab');
      await call('Input.dispatchKeyEvent',{type:'keyDown',key:' ',code:'Space',windowsVirtualKeyCode:32,text:' '});await call('Input.dispatchKeyEvent',{type:'keyUp',key:' ',code:'Space',windowsVirtualKeyCode:32});
      await waitDom(`document.getElementById('manual-pt').classList.contains('active')&&document.getElementById('manual-pt').getBoundingClientRect().height>0&&!document.getElementById('manual-es').getBoundingClientRect().height`,'Portuguese manual tab via keyboard');
      assert(await evaluate(`document.getElementById('manual-pt').textContent.includes('Manual Completo')&&!!document.getElementById('manual-hotkeys-list-pt')`),'Portuguese manual content/hotkeys present');
      await evaluate(`document.querySelectorAll('.manual-tab-btn')[0].click()`);
      await waitDom(`document.getElementById('manual-en').classList.contains('active')`,'manual English restored');
      const backPoint=await evaluate(`(()=>{const e=document.getElementById('native-manual-back'),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),disabled:!!e.disabled};})()`);
      assert(!backPoint.disabled&&backPoint.hit,'manual return button hit-testable');
      await mouseClick(backPoint.x,backPoint.y);
      await waitDom(`!document.body.classList.contains('aion-manual-page-open')&&document.getElementById('native-manual-page').hidden&&document.getElementById('main').getBoundingClientRect().height>0`,'performance view restored after BACK');
      const returned=await evaluate(`(()=>{const open=document.getElementById('native-manual-open');return {scrollY:window.scrollY,expanded:open.getAttribute('aria-expanded'),activeId:document.activeElement?.id||'',perfVisible:document.getElementById('main').getBoundingClientRect().height>0,manualHidden:document.getElementById('native-manual-page').hidden};})()`);
      assert(returned.perfVisible&&returned.manualHidden&&returned.expanded==='false','BACK restores performance view: '+JSON.stringify(returned));
      assert.equal(returned.scrollY,openPoint.scrollY,'return restores prior scroll position');
      assert.equal(returned.activeId,'native-manual-open','return restores focus to header ? button');
      const afterManual=manualState(await snapshot());
      assert.equal(JSON.stringify(afterManual.tracks),JSON.stringify(beforeState.tracks),'manual page preserves loop state');
      assert.equal(JSON.stringify(afterManual.drones),JSON.stringify(beforeState.drones),'manual page preserves drone state');
      assert.equal(JSON.stringify(afterManual.samplers),JSON.stringify(beforeState.samplers),'manual page preserves sampler state');
      assert.equal(afterManual.generation,beforeState.generation,'manual page leaves audio generation unchanged');
      assert.equal(afterManual.audioReady,beforeState.audioReady);assert.equal(afterManual.lastRequestId,beforeState.lastRequestId,'manual page navigation dispatches no transport command');
      assert(afterManual.frame>beforeState.frame,'audio callbacks continue while manual page open');
      // Keyboard Enter opens the header ?; Escape returns, still without transport.
      await evaluate(`(()=>{const b=document.getElementById('native-manual-open');b.focus({preventScroll:true});})()`);
      assert.equal(await evaluate(`document.activeElement?.id`),'native-manual-open','header ? focusable for keyboard navigation');
      await call('Input.dispatchKeyEvent',{type:'keyDown',key:'Enter',code:'Enter',windowsVirtualKeyCode:13,text:'\r'});await call('Input.dispatchKeyEvent',{type:'keyUp',key:'Enter',code:'Enter',windowsVirtualKeyCode:13});
      await waitDom(`document.body.classList.contains('aion-manual-page-open')&&!document.getElementById('native-manual-page').hidden&&document.getElementById('manual-en').getBoundingClientRect().height>0`,'keyboard Enter opens manual page');
      await call('Input.dispatchKeyEvent',{type:'keyDown',key:'Escape',code:'Escape',windowsVirtualKeyCode:27});await call('Input.dispatchKeyEvent',{type:'keyUp',key:'Escape',code:'Escape',windowsVirtualKeyCode:27});
      await waitDom(`!document.body.classList.contains('aion-manual-page-open')&&document.getElementById('native-manual-page').hidden&&document.getElementById('main').getBoundingClientRect().height>0`,'Escape returns from manual page');
      const finalManual=manualState(await snapshot());
      assert.equal(finalManual.lastRequestId,beforeState.lastRequestId,'manual keyboard open/return dispatches no transport command');
      assert.equal(JSON.stringify(finalManual.tracks),JSON.stringify(beforeState.tracks));assert.equal(JSON.stringify(finalManual.drones),JSON.stringify(beforeState.drones));assert.equal(JSON.stringify(finalManual.samplers),JSON.stringify(beforeState.samplers));
      assert(finalManual.frame>afterManual.frame,'audio continues after manual return');
      console.log('PASS: header ? opens dedicated EN/ES/PT manual page via real pointer/keyboard with hotkey list IDs, restores prior scroll/view and preserves loop/drone/sampler state and active audio at '+process.argv[2]);
    }
    if(process.argv.includes('--sampler-only')){
        // Real 64/128 pointer workflow through the production Engine: the shared
        // native sampler owner drives pad controls while loop clip/history stay
        // untouched. Output capture reads the production stereo master PCM.
        const fs=require('node:fs'), nodePath=require('node:path');
        const samplerDir=pcmDirectory;
        const rate=48000, frames=Math.round(rate*0.25);
        const makeWav=(name,leftAmp,rightAmp)=>{
            const bytes=frames*4, buffer=Buffer.alloc(44+bytes);
            buffer.write('RIFF',0,'ascii');buffer.writeUInt32LE(36+bytes,4);buffer.write('WAVE',8,'ascii');
            buffer.write('fmt ',12,'ascii');buffer.writeUInt32LE(16,16);buffer.writeUInt16LE(1,20);
            buffer.writeUInt16LE(2,22);buffer.writeUInt32LE(rate,24);buffer.writeUInt32LE(rate*4,28);
            buffer.writeUInt16LE(4,32);buffer.writeUInt16LE(16,34);
            buffer.write('data',36,'ascii');buffer.writeUInt32LE(bytes,40);
            for(let i=0;i<frames;++i){
                const t=i/rate;
                buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*440*t)*leftAmp*32767),44+i*4);
                buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*660*t)*rightAmp*32767),46+i*4);
            }
            const file=nodePath.join(samplerDir,name);fs.writeFileSync(file,buffer);return file;
        };
        const fileA=makeWav('sA.wav',0.5,0.0), fileB=makeWav('sB.wav',0.0,0.4);
        const padDom=async id=>evaluate(`(()=>{const root=document.getElementById('sampler-track-${id}');if(!root)return null;const canvas=document.getElementById('samp-wave-${id}');let drawn=0;if(canvas){const d=canvas.getContext('2d').getImageData(0,0,canvas.width,canvas.height).data;for(let i=3;i<d.length;i+=4)if(d[i])drawn++;}const q=s=>root.querySelector(s);return {
            state:root.dataset.state,status:q('[data-sampler-status]')?.textContent,
            action:q('[data-sampler-action]')?.textContent,actionDisabled:q('[data-sampler-action]')?.disabled,actionPressed:q('[data-sampler-action]')?.getAttribute('aria-pressed'),
            mute:q('[data-sampler-mute]')?.textContent,mutePressed:q('[data-sampler-mute]')?.getAttribute('aria-pressed'),muteActive:q('[data-sampler-mute]')?.classList.contains('is-active'),
            soloPressed:q('[data-sampler-solo]')?.getAttribute('aria-pressed'),soloActive:q('[data-sampler-solo]')?.classList.contains('is-active'),
            loopPressed:q('[data-sampler-loop]')?.getAttribute('aria-pressed'),loopActive:q('[data-sampler-loop]')?.classList.contains('is-active'),
            reverseDisabled:q('[data-sampler-reverse]')?.disabled,normalizeDisabled:q('[data-sampler-normalize]')?.disabled,
            badgeHidden:q('[data-sampler-loop-badge]')?.hidden,
            name:q('[data-sampler-name]')?.value,
            volume:document.getElementById('samp_vol_${id}')?.textContent,
            pan:document.getElementById('samp_pan_${id}')?.textContent,drawn};})()`);
        const waitPad=async(id,predicate,label)=>{let value;for(let n=0;n<160;++n){value=await padDom(id);if(predicate(value))return value;await delay(40);}assert.fail('Timed out: '+label+' '+JSON.stringify(value));};
        const padRequest=async payload=>evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({...${JSON.stringify(payload)},generation:s.generation,expiresAt:Date.now()+4000});})()`);
        const capturePcm=async label=>{
            const names=['output-capture.json','output-capture.bin','output-capture-started','output-capture-armed','output-capture-stop','output-capture-rejected.json'];
            for(const name of names)try{fs.unlinkSync(nodePath.join(samplerDir,name));}catch{}
            const serial=(Date.now()%900000000)+1;
            fs.writeFileSync(nodePath.join(samplerDir,'output-capture-start'),String(serial));
            let armed=false;
            for(let n=0;n<200;++n){if(fs.existsSync(nodePath.join(samplerDir,'output-capture-armed'))){armed=true;break;}await delay(20);}
            assert(armed,'Output capture armed: '+label);
            await delay(320);
            fs.writeFileSync(nodePath.join(samplerDir,'output-capture-stop'),'1');
            let report=null;
            for(let n=0;n<300;++n){try{report=JSON.parse(fs.readFileSync(nodePath.join(samplerDir,'output-capture.json'),'utf8'));if(report.serial===serial)break;report=null;}catch{}await delay(20);}
            assert(report&&report.wrote&&report.frames>0&&!report.truncated&&!report.discontinuous,label+' capture evidence: '+JSON.stringify(report));
            const raw=fs.readFileSync(nodePath.join(samplerDir,'output-capture.bin'));
            assert.equal(raw.length,report.frames*2*4,label+' capture length');
            const samples=new Float32Array(raw.buffer.slice(raw.byteOffset,raw.byteOffset+raw.length));
            let peakLeft=0,peakRight=0,rmsLeft=0,rmsRight=0;
            for(let i=0;i<report.frames;++i){
                const left=samples[i*2],right=samples[i*2+1];
                peakLeft=Math.max(peakLeft,Math.abs(left));peakRight=Math.max(peakRight,Math.abs(right));
                rmsLeft+=left*left;rmsRight+=right*right;
            }
            return {report,peakLeft,peakRight,rmsLeft:Math.sqrt(rmsLeft/report.frames),rmsRight:Math.sqrt(rmsRight/report.frames)};
        };
        const dragSlider=async(selector,fromFraction,toFraction)=>{
            const box=await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing slider '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',inline:'nearest',behavior:'instant'});const r=e.getBoundingClientRect();return {left:r.left,top:r.top,width:r.width,height:r.height};})()`);
            const y=box.top+box.height/2;
            const x0=box.left+box.width*fromFraction, x1=box.left+box.width*toFraction;
            await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:x0,y});
            await call('Input.dispatchMouseEvent',{type:'mousePressed',x:x0,y,button:'left',clickCount:1});
            for(let step=1;step<=4;++step)await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:x0+(x1-x0)*step/4,y,button:'left',buttons:1});
            await delay(30);
            await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:x1,y,button:'left',clickCount:1});
        };
        const injectPicker=async file=>{
            for(const name of ['sampler-picker.json','sampler-picker-ack'])try{fs.unlinkSync(nodePath.join(samplerDir,name));}catch{}
            fs.writeFileSync(nodePath.join(samplerDir,'sampler-picker.json'),JSON.stringify({path:file}));
            for(let n=0;n<200;++n){if(fs.existsSync(nodePath.join(samplerDir,'sampler-picker-ack')))return;await delay(20);}
            assert.fail('Mouse host accepted the sampler picker destination');
        };
        const setPadValue=async(selector,value)=>{
            await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});e.value=${JSON.stringify(String(value))};e.dispatchEvent(new Event('input',{bubbles:true}));e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
        };
        const initial=await snapshot();
        assert(initial.samplers[0].state==='empty'&&initial.samplers[1].state==='empty','Sampler pointer test starts from empty pads');
        const defaultSamplerChain='QCTFODBKZG';
        assert(initial.samplers.every(s=>s.signalChain===defaultSamplerChain&&s.chain?.order===defaultSamplerChain),'New samplers start with the regular loop default FX chain derived for samplers');
        assert(initial.samplers.every(s=>!s.chain.reverse&&!s.chain.equalizer.enabled&&!s.chain.compressor.enabled&&!s.chain.delay.enabled&&!s.chain.reverb.enabled&&!s.chain.dusk.enabled&&!s.chain.zigZ.enabled&&!s.chain.griz.enabled&&s.chain.drives.every(d=>!d.enabled)),'Default sampler chains start neutral with all effects bypassed');
        await evaluate(`document.querySelectorAll('.main-tab-btn')[2].click()`);
        assert(await evaluate(`document.getElementById('ws-tracker').classList.contains('active')&&document.querySelector('#samplers-content .sampler-track').getBoundingClientRect().height>0`),'Sampler pads are visible in the existing SONG TRACKER tab');
        {
            const samplerFxDom=async id=>evaluate(`(()=>{const root=document.getElementById('sampler-track-${id}');if(!root)return null;const q=s=>root.querySelector(s);const links=q('[data-sampler-fx-links="${id}"]');return {
                fx:q('[data-sampler-fx-open="${id}"]')?.textContent,
                fullOptions:[...(q('[data-sampler-full-preset="${id}"]')?.options||[])].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled})),
                chainOptions:[...(q('[data-sampler-chain-preset="${id}"]')?.options||[])].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled})),
                chain:q('[data-sampler-chain="${id}"]')?.value,
                links:[...(links?.children||[])].map(h=>{const i=h.querySelector('input'),l=h.querySelector('button,a');return {letter:i?.dataset?.samplerFx,text:l?.textContent,checked:i?.checked,disabled:i?.disabled,linkDisabled:l?.disabled,placed:l?.dataset?.placed};}),
                existing:['name','action','load','mute','solo','loop','reverse','normalize'].every(k=>!!q('[data-sampler-'+k+'="${id}"]'))};})()`);
            const watchSamplerFxDom=async(id,predicate,label)=>{let value;for(let n=0;n<160;++n){value=await samplerFxDom(id);if(value&&predicate(value))return value;await delay(40);}assert.fail('Timed out: '+label+' '+JSON.stringify(value));};
            const fxScopeState=async()=>evaluate(`(()=>{const tab=document.getElementById('native-fx-tab-sampler-0'),mount=document.querySelector('#fx-controls-container > [data-fx-scope="sampler"][data-sampler-id="0"]');return {
                exists:!!tab&&!!mount,text:tab?.textContent,label:tab?.getAttribute('aria-label'),active:!!tab?.classList.contains('active'),
                display:mount?getComputedStyle(mount).display:'',
                panels:mount?[...mount.querySelectorAll('.retro-module')].map(m=>({key:m.dataset.effectKey,title:m.querySelector('.module-header span')?.textContent,back:m.querySelector('[data-fx-return]')?.getAttribute('aria-label')})):[]};})()`);
            const controls=await samplerFxDom(0);
            assert(controls?.existing&&controls.fx==='FX','Sampler cards retain existing controls and add the FX button: '+JSON.stringify(controls));
            assert(controls.fullOptions.length>1&&controls.fullOptions.some(o=>o.value&&!o.disabled)&&controls.fullOptions.some(o=>o.disabled),'Sampler FULL PRESET selector keeps catalog names and unavailable guards: '+JSON.stringify(controls.fullOptions.slice(0,8)));
            assert(controls.chainOptions.some(o=>o.value==='factory:Master Glue'&&!o.disabled),'Sampler CHAIN PRESET selector lists shared factory orders: '+JSON.stringify(controls.chainOptions.slice(0,4)));
            assert(controls.chain===defaultSamplerChain&&controls.links.length===11&&controls.links[0].letter==='reverse'&&controls.links[0].text==='Rvers'&&controls.links.slice(1).map(l=>l.letter).join('')===defaultSamplerChain,'Default sampler chain shows all matching links immediately on first paint: '+JSON.stringify(controls));
            assert(controls.links.slice(1).every(l=>l.placed==='true'&&!l.disabled&&!l.linkDisabled&&l.checked===false),'Default sampler effect links are placed, enabled and neutral');
            const chainField='#sampler-track-0 [data-sampler-chain="0"]';
            await click(chainField);
            await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(chainField)});e.select();})()`);
            await call('Input.insertText',{text:'QCB'});
            await evaluate(`document.querySelector(${JSON.stringify(chainField)}).blur()`);
            await wait(s=>s.samplers[0].signalChain==='QCB'&&s.samplers[0].chain?.order==='QCB','Sampler FX chain field edit accepted');
            const chained=await watchSamplerFxDom(0,d=>d.chain==='QCB'
                &&d.links.length===4&&d.links[0].letter==='reverse'
                &&d.links.slice(1).map(l=>l.letter).join('')==='QCB','Sampler FX links reconcile edited chain');
            assert(!chained.links[0].linkDisabled&&!chained.links[0].disabled
                &&chained.links.slice(1).every(l=>!l.linkDisabled&&l.placed==='true'&&!l.disabled)
                ,'Sampler effect links and bypass checkboxes are active for placed effects: '+JSON.stringify(chained.links));
            assert.equal(chained.links[0].checked,false,'Sampler chain Reverse checkbox starts unchecked');
            // A real rejected chain edit keeps the accepted chain/links and restores the field.
            await click(chainField);
            await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(chainField)});e.select();})()`);
            await call('Input.insertText',{text:'QQ'});
            await evaluate(`document.querySelector(${JSON.stringify(chainField)}).blur()`);
            const rejectedChain=await watchSamplerFxDom(0,d=>d.chain==='QCB'&&d.links.length===4&&d.links.slice(1).map(l=>l.letter).join('')==='QCB','Rejected duplicate sampler chain restores accepted chain');
            assert.equal(rejectedChain.links[0].checked,false,'Rejected chain edit does not toggle Reverse');
            await wait(s=>s.samplers[0].signalChain==='QCB'&&s.samplers[0].chain?.order==='QCB','Native rejected chain edit left QCB intact');
            // Real 64/128 Rvers checkbox toggle/repaint and fast clicks through
            // the production WebView2 pointer path.
            const reverseToggle='#sampler-track-0 [data-sampler-fx-links="0"] input[data-sampler-fx="reverse"]';
            await click(reverseToggle);
            const reverseOn=await wait(s=>s.samplers[0].chain?.reverse===true,'Sampler chain Reverse pointer enabled');
            let reverseDom=await watchSamplerFxDom(0,d=>d.links[0].checked===true,'Sampler Rvers checkbox repaints checked before snapshot');
            assert.equal(reverseDom.links[0].checked,true);
            await delay(260);
            reverseDom=await watchSamplerFxDom(0,d=>d.links[0].checked===true,'Sampler Rvers checkbox stays checked across polls');
            const reverseStable=await snapshot();
            assert.equal(reverseStable.samplers[0].chain.reverse,true,'Sampler chain Reverse remains accepted across repaints');
            assert.equal(reverseStable.samplers[0].signalChain,'QCB','Reverse toggle does not change sampler chain membership');
            assert.equal(reverseOn.samplers[0].signalChain,'QCB');
            const beforeRapidReverse=(await snapshot()).samplers[0].chainRevision;
            await click(reverseToggle,{hold:5});
            await click(reverseToggle,{hold:5});
            const rapidReverse=await wait(s=>s.samplers[0].chainRevision>=beforeRapidReverse+2&&s.samplers[0].chain?.reverse===true,'Two rapid Rvers clicks are both accepted and settle checked');
            assert(rapidReverse.samplers[0].signalChain==='QCB','Rapid Reverse clicks keep the chain');
            await delay(220);
            const rapidDom=await watchSamplerFxDom(0,d=>d.links[0].checked===true&&d.chain==='QCB','Rapid Rvers clicks repaint stable checked state');
            assert(rapidDom.links.slice(1).map(l=>l.letter).join('')==='QCB','Rapid Reverse clicks preserve every effect link');
            // Bypass preserves the chain link/checkbox membership while the
            // native accepted state is authoritative.
            const eqToggle='#sampler-track-0 [data-sampler-fx-links="0"] input[data-sampler-fx="Q"]';
            await click(eqToggle);
            await wait(s=>s.samplers[0].chain?.equalizer?.enabled===true,'Sampler Q enable pointer accepted');
            const enabledEq=await watchSamplerFxDom(0,d=>d.links.length===4&&d.links[1].letter==='Q'&&d.links[1].checked===true&&d.links[1].placed==='true'&&!d.links[1].linkDisabled,'Enabled Q repaints checked with link intact');
            assert(enabledEq.links.slice(1).every(l=>l.letter&&l.placed==='true'),'Enable does not erase any sampler link');
            await click(eqToggle);
            await wait(s=>s.samplers[0].chain?.equalizer?.enabled===false,'Sampler Q bypass pointer accepted');
            const bypassed=await watchSamplerFxDom(0,d=>d.links.length===4&&d.links[1].letter==='Q'&&d.links[1].checked===false&&d.links[1].placed==='true'&&!d.links[1].linkDisabled,'Bypass keeps the Q link and places it');
            assert(bypassed.links.slice(1).every(l=>l.letter&&l.placed==='true'),'Bypass does not erase any sampler link');
            await click('#sampler-track-0 [data-sampler-fx-open="0"]');
            const opened=await watchSamplerFxDom(0,()=>true,'Sampler FX scope selected');
            void opened;
            let scopeState;
            for(let n=0;n<160;++n){scopeState=await fxScopeState();if(scopeState.exists&&scopeState.active&&scopeState.display==='grid')break;await delay(40);}
            assert(scopeState.exists&&scopeState.text==='Sampler 1'&&scopeState.label==='Sampler 1 effects controls'&&scopeState.active&&scopeState.display==='grid','Sampler FX button opens named Effects Controls scope: '+JSON.stringify(scopeState));
            assert.deepEqual(scopeState.panels.map(p=>p.key),['eq','compressor','reverb'],'Sampler FX scope provisions the shared regular panels for the placed chain');
            assert(scopeState.panels.every(p=>p.title&&p.back==='Return to Sampler 1'),'Sampler FX panels carry sampler labels and return navigation: '+JSON.stringify(scopeState.panels));
            await click('#sampler-track-0 [data-sampler-fx-link="Q"]');
            await delay(80);
            assert((await fxScopeState()).active,'Sampler effect link selects the named Effects Controls scope');
            const fxReset=await padRequest({operation:'sampler',action:'chainReset',id:0});
            assert(fxReset?.ok,'Sampler FX chain reset after UI inspection');
            await wait(s=>s.samplers[0].signalChain===''&&s.samplers[0].chain?.order==='','Sampler FX chain reset accepted');
            const cleared=await watchSamplerFxDom(0,d=>d.chain===''&&d.links.length===1&&d.links[0].letter==='reverse','Sampler FX links reconcile reset chain');
            assert(cleared.links[0].text==='Rvers','Reset sampler chain keeps the Rvers link');
        }
        assert((await padDom(0)).reverseDisabled&&(await padDom(0)).normalizeDisabled,'Empty sampler pad transform buttons stay disabled with truthful guards');
        assert((await padDom(1)).reverseDisabled&&(await padDom(1)).normalizeDisabled,'Second empty sampler pad transform buttons stay disabled');
        const baselineLoops=JSON.stringify(initial.tracks.map(t=>({waveformId:t.waveformId,length:t.length,state:t.state,undoCount:t.undoCount,redoCount:t.redoCount,muted:t.muted,solo:t.solo})));
        const baselineRequest=initial.lastRequestId;
        const assertNormalGlobalStatus=async label=>{
            const text=await evaluate(`document.getElementById('native-status')?.textContent||''`);
            assert(text.startsWith('INPUT ')&&!text.includes('Choose a WAV file'),label+': '+text);
        };
        // Native WAV decoder load through actual LOAD pointer clicks; the test
        // host injects only the chooser destination, never decoded PCM/state.
        // A cancelled picker prompt must not pin the shared global status/error.
        await injectPicker(nodePath.join(samplerDir,'missing-sampler.wav'));
        await click('#sampler-track-0 [data-sampler-load="0"]');
        await wait(s=>!s.samplerChooserOpen&&s.samplerChooserStatus==='Sampler file selection cancelled','Sampler LOAD cancel reported');
        assert(!(await snapshot()).samplers[0].hasClip,'Cancelled LOAD leaves pad empty');
        await waitPad(0,d=>d.state==='empty'&&d.status==='Sampler file selection cancelled'&&d.actionDisabled,'Sampler 0 pad shows LOAD cancel feedback');
        await assertNormalGlobalStatus('Sampler LOAD cancel leaves normal global status');
        const corruptFile=nodePath.join(samplerDir,'corrupt.wav');
        fs.writeFileSync(corruptFile,Buffer.from('not a RIFF/WAVE file - corrupt sampler fixture'));
        await injectPicker(corruptFile);
        await click('#sampler-track-0 [data-sampler-load="0"]');
        const rejected=await wait(s=>!s.samplerChooserOpen&&s.samplerChooserStatus.startsWith('Sample rejected:'),'Sampler corrupt WAV rejected with visible status');
        assert(!rejected.samplers[0].hasClip&&rejected.samplers[0].state==='empty','Rejected LOAD leaves pad empty');
        await waitPad(0,d=>d.state==='empty'&&d.status===rejected.samplerChooserStatus&&d.actionDisabled,'Sampler 0 pad shows LOAD error feedback');
        await assertNormalGlobalStatus('Sampler LOAD error leaves normal global status');
        await injectPicker(fileA);
        await click('#sampler-track-0 [data-sampler-load="0"]');
        let loadedA=await wait(s=>s.samplers[0].hasClip&&s.samplers[0].clipFrames===frames&&s.samplers[0].name==='sA.wav'&&s.samplers[0].clipSampleRate===rate,'Sampler 0 LOAD click installs decoded WAV');
        assert(loadedA.samplers[0].waveformPeaks?.length===64&&loadedA.samplers[0].waveformPeaks.some(v=>v>0.1),'LOAD click publishes waveform peaks');
        assert.equal(loadedA.samplers[0].state,'stopped','LOAD click leaves pad stopped and loaded');
        await waitPad(0,d=>d.status==='Sampler 1 loaded','Sampler 0 pad shows LOAD success notice');
        await waitPad(0,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&!d.actionDisabled,'Sampler 0 pad reconciles loaded state');
        await assertNormalGlobalStatus('Sampler LOAD success leaves normal global status');
        await injectPicker(fileB);
        await click('#sampler-track-1 [data-sampler-load="1"]');
        const loadedB=await wait(s=>s.samplers[1].hasClip&&s.samplers[1].clipFrames===frames&&s.samplers[1].name==='sB.wav','Sampler 1 LOAD click installs decoded WAV');
        assert.equal(loadedB.samplers[1].state,'stopped','Sampler 1 loaded stopped');
        await waitPad(1,d=>d.status==='Sampler 2 loaded','Sampler 1 pad shows LOAD success notice');
        await waitPad(1,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&!d.actionDisabled,'Sampler 1 pad reconciles loaded state');
        // Play/stop through the pad action button; silence after stop is measured
        // from the production master output rather than inferred from UI text.
        await click('#sampler-track-0 [data-sampler-action="0"]');
        const playing0=await wait(s=>s.samplers[0].playing,'Sampler 0 action PLAY pointer');
        assert.equal(playing0.samplers[0].state,'playing');await waitPad(0,d=>d.state==='playing'&&d.status==='PLAYING'&&d.action==='STOP'&&d.actionPressed==='true','Playing pad 0 reconciles');
        const pcmLeftOnly=await capturePcm('left-only sampler 0 active');
        assert(pcmLeftOnly.peakLeft>0.03&&pcmLeftOnly.peakRight<0.002,'Center-panned left-only sampler PCM is stereo-separated: '+JSON.stringify({left:pcmLeftOnly.peakLeft,right:pcmLeftOnly.peakRight}));
        await click('#sampler-track-0 [data-sampler-action="0"]');
        await wait(s=>!s.samplers[0].playing,'Sampler 0 action STOP pointer');
        await waitPad(0,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&d.actionPressed==='false','Stopped pad 0 reconciles');
        await wait(s=>s.outputPeak<0.002,'Sampler 0 STOP silences output');
        const silentCapture=await capturePcm('sampler 0 stopped silence');
        assert(silentCapture.peakLeft<0.002&&silentCapture.peakRight<0.002,'Stopped sampler produces no stale PCM: '+JSON.stringify({left:silentCapture.peakLeft,right:silentCapture.peakRight}));
        // Both playing at center: left-only A in left channel, right-only B in right.
        await click('#sampler-track-0 [data-sampler-action="0"]');
        await click('#sampler-track-1 [data-sampler-action="1"]');
        await wait(s=>s.samplers[0].playing&&s.samplers[1].playing,'Both sampler pads play');
        await delay(80);
        let both=await capturePcm('both samplers active');
        assert(both.peakLeft>0.03&&both.peakRight>0.03,'Both samplers produce stereo PCM: '+JSON.stringify({left:both.peakLeft,right:both.peakRight}));
        // Mute sampler 1: right energy disappears while left keeps sounding.
        await click('#sampler-track-1 [data-sampler-mute="1"]');
        await wait(s=>s.samplers[1].muted,'Mute sampler 1 pointer');
        await waitPad(1,d=>d.mute==='UNMUTE'&&d.mutePressed==='true'&&d.muteActive,'Muted pad 1 reconciles');
        await delay(80);
        const muteRight=await capturePcm('sampler 1 muted');
        assert(muteRight.peakLeft>0.03&&muteRight.peakRight<0.002,'Mute isolates sampler 1 while sampler 0 stays audible: '+JSON.stringify({left:muteRight.peakLeft,right:muteRight.peakRight}));
        await click('#sampler-track-1 [data-sampler-mute="1"]');
        await wait(s=>!s.samplers[1].muted,'Unmute sampler 1 pointer');
        await waitPad(1,d=>d.mute==='MUTE'&&d.mutePressed==='false'&&!d.muteActive,'Unmuted pad 1 reconciles');
        await click('#sampler-track-0 [data-sampler-mute="0"]');
        await wait(s=>s.samplers[0].muted,'Mute sampler 0 pointer');
        await waitPad(0,d=>d.mute==='UNMUTE'&&d.mutePressed==='true','Muted pad 0 reconciles');
        await delay(80);
        const muteLeft=await capturePcm('sampler 0 muted');
        assert(muteLeft.peakLeft<0.002&&muteLeft.peakRight>0.03,'Mute isolates sampler 0 while sampler 1 stays audible: '+JSON.stringify({left:muteLeft.peakLeft,right:muteLeft.peakRight}));
        await click('#sampler-track-0 [data-sampler-mute="0"]');
        await wait(s=>!s.samplers[0].muted,'Unmute sampler 0 pointer');
        await waitPad(0,d=>d.mute==='MUTE'&&d.mutePressed==='false','Unmuted pad 0 reconciles');
        // Solo isolation: only sampler 0 audible, then only sampler 1.
        await click('#sampler-track-0 [data-sampler-solo="0"]');
        await wait(s=>s.samplers[0].solo&&!s.samplers[1].solo&&s.soloId===0,'Solo sampler 0 pointer');
        await waitPad(0,d=>d.soloPressed==='true'&&d.soloActive,'Soloed pad 0 reconciles');
        await waitPad(1,d=>d.soloPressed==='false'&&!d.soloActive,'Non-solo pad 1 reconciles');
        await delay(80);
        const solo0=await capturePcm('sampler 0 soloed');
        assert(solo0.peakLeft>0.03&&solo0.peakRight<0.002,'Solo isolates sampler 0 from sampler 1: '+JSON.stringify({left:solo0.peakLeft,right:solo0.peakRight}));
        await click('#sampler-track-1 [data-sampler-solo="1"]');
        await wait(s=>s.samplers[1].solo&&!s.samplers[0].solo&&s.soloId===1,'Transfer solo to sampler 1 pointer');
        await waitPad(0,d=>d.soloPressed==='false'&&!d.soloActive,'Former solo pad 0 reconciles');
        await waitPad(1,d=>d.soloPressed==='true'&&d.soloActive,'Soloed pad 1 reconciles');
        await delay(80);
        const solo1=await capturePcm('sampler 1 soloed');
        assert(solo1.peakLeft<0.002&&solo1.peakRight>0.03,'Solo isolates sampler 1 from sampler 0: '+JSON.stringify({left:solo1.peakLeft,right:solo1.peakRight}));
        await click('#sampler-track-1 [data-sampler-solo="1"]');
        await wait(s=>s.soloId===-1&&!s.samplers[0].solo&&!s.samplers[1].solo,'Release sampler solo pointer');
        await waitPad(0,d=>d.soloPressed==='false'&&!d.soloActive,'Pad 0 solo clears');
        await waitPad(1,d=>d.soloPressed==='false'&&!d.soloActive,'Pad 1 solo clears');
        // Pan isolation: drag the real range slider for left-only sampler 0 from
        // center to hard right, then back to center.
        await click('#sampler-track-1 [data-sampler-action="1"]');
        await wait(s=>!s.samplers[1].playing,'Stop sampler 1 for pan check');
        await delay(80);
        const center=await capturePcm('sampler 0 centered');
        assert(center.peakLeft>0.03&&center.peakRight<0.002,'Center pan preserves left-only channel separation: '+JSON.stringify({left:center.peakLeft,right:center.peakRight}));
        await dragSlider('#sampler-track-0 input[data-sampler-param="pan"]',0.5,0.99);
        const panned=await wait(s=>s.samplers[0].pan===10,'Pan slider pointer drag reaches hard right 10');
        await waitPad(0,d=>d.pan==='10','Pan output reconciles to 10');
        await delay(80);
        const hardRight=await capturePcm('sampler 0 hard right');
        assert(hardRight.peakLeft<0.002&&hardRight.peakRight>0.03,'Hard-right pan moves sampler 0 energy to the right channel: '+JSON.stringify({left:hardRight.peakLeft,right:hardRight.peakRight}));
        await dragSlider('#sampler-track-0 input[data-sampler-param="pan"]',0.99,0.5);
        await wait(s=>s.samplers[0].pan===5,'Pan slider pointer drag returns to center 5');
        await waitPad(0,d=>d.pan==='5','Pan output reconciles to 5');
        await delay(80);
        const recentered=await capturePcm('sampler 0 recentered');
        assert(recentered.peakLeft>0.03&&recentered.peakRight<0.002,'Center pan restores channel separation: '+JSON.stringify({left:recentered.peakLeft,right:recentered.peakRight}));
        const afterSamplerOps=await snapshot();
        assert.equal(afterSamplerOps.lastRequestId,baselineRequest,'Sampler controls never dispatch loop commands');
        await evaluate('document.activeElement?.blur()');
        // Real pointer REVERSE/NORMALIZE clicks use the existing reference pad
        // buttons without changing loop clip identity or history.
        {
            const transformFrames=frames;
            const dataBytes=transformFrames*4, buffer=Buffer.alloc(44+dataBytes);
            buffer.write('RIFF',0,'ascii');buffer.writeUInt32LE(36+dataBytes,4);buffer.write('WAVE',8,'ascii');
            buffer.write('fmt ',12,'ascii');buffer.writeUInt32LE(16,16);buffer.writeUInt16LE(1,20);
            buffer.writeUInt16LE(2,22);buffer.writeUInt32LE(rate,24);buffer.writeUInt32LE(rate*4,28);
            buffer.writeUInt16LE(4,32);buffer.writeUInt16LE(16,34);
            buffer.write('data',36,'ascii');buffer.writeUInt32LE(dataBytes,40);
            for(let i=0;i<transformFrames;++i){
                const t=i/rate, progress=transformFrames>1?i/(transformFrames-1):0;
                const rise=0.05+0.50*progress, rightRise=0.08+0.47*progress;
                buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*330*t)*rise*32767),44+i*4);
                buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*550*t)*rightRise*32767),46+i*4);
            }
            const fileT=nodePath.join(samplerDir,'sT.wav');fs.writeFileSync(fileT,buffer);
            assert((await padDom(2)).reverseDisabled&&(await padDom(2)).normalizeDisabled,'Empty sampler pad 2 transform buttons disabled');
            await injectPicker(fileT);
            await click('#sampler-track-2 [data-sampler-load="2"]');
            const loadedT=await wait(s=>s.samplers[2].hasClip&&s.samplers[2].clipFrames===transformFrames&&s.samplers[2].name==='sT.wav'&&s.samplers[2].waveformPeaks?.length===64,'Sampler 2 transform fixture loads');
            await waitPad(2,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&!d.actionDisabled&&!d.reverseDisabled&&!d.normalizeDisabled&&d.drawn>100,'Transform pad reconciles enabled controls and waveform');
            const canvasSignature=async id=>await evaluate(`document.getElementById('samp-wave-${id}').toDataURL()`);
            const waitCanvasChange=async(id,previous,label)=>{
                for(let n=0;n<160;++n){
                    const current=await canvasSignature(id);
                    if(current!==previous)return current;
                    await delay(50);
                }
                assert.fail('Timed out: '+label);
            };
            const peaksEnergy=(peaks,start,end)=>peaks.slice(start,end).reduce((sum,v)=>sum+Math.abs(Number(v)||0),0);
            const initialCanvas=await canvasSignature(2);
            assert(peaksEnergy(loadedT.samplers[2].waveformPeaks,56,64)>peaksEnergy(loadedT.samplers[2].waveformPeaks,0,8)*1.5,'Transform fixture rises toward its end before reverse: '+JSON.stringify(loadedT.samplers[2].waveformPeaks));
            await click('#sampler-track-2 [data-sampler-action="2"]');
            await wait(s=>s.samplers[2].playing,'Transform fixture pad plays before reverse');
            await click('#sampler-track-2 [data-sampler-reverse="2"]');
            const reversed=await wait(s=>s.samplers[2].hasClip&&!s.samplers[2].playing&&s.samplers[2].clipId!==loadedT.samplers[2].clipId&&s.samplers[2].clipFrames===transformFrames,'REVERSE pointer stops playback and publishes fresh clip identity');
            await waitPad(2,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&!d.reverseDisabled&&!d.normalizeDisabled&&d.drawn>100,'Reversed transform pad reconciles stopped/enabled waveform');
            const reversedCanvas=await canvasSignature(2);
            assert(peaksEnergy(reversed.samplers[2].waveformPeaks,0,8)>peaksEnergy(reversed.samplers[2].waveformPeaks,56,64)*1.5,'REVERSE pointer flips published waveform peaks: '+JSON.stringify(reversed.samplers[2].waveformPeaks));
            assert(reversedCanvas!==initialCanvas,'REVERSE pointer redraws pad waveform canvas');
            await click('#sampler-track-2 [data-sampler-normalize="2"]');
            const normalized=await wait(s=>s.samplers[2].hasClip&&!s.samplers[2].playing&&s.samplers[2].clipId!==reversed.samplers[2].clipId&&s.samplers[2].waveformPeaks?.length===64&&Math.max(...s.samplers[2].waveformPeaks.map(Number))>0.9,'NORMALIZE pointer publishes fresh peak-normalized clip');
            await waitPad(2,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&!d.reverseDisabled&&!d.normalizeDisabled&&d.drawn>100,'Normalized transform pad reconciles waveform');
            const normalizedCanvas=await waitCanvasChange(2,reversedCanvas,'NORMALIZE pointer redraws pad waveform canvas');
            assert(normalizedCanvas!==reversedCanvas,'NORMALIZE pointer redraws pad waveform canvas');
            assert(Math.max(...normalized.samplers[2].waveformPeaks.map(Number))<=1.001,'NORMALIZE pointer waveform peaks bounded at 0 dBFS');
            assert(normalized.samplers[2].name==='sT.wav','Sampler transforms preserve the pad name');
            const clearPad2=await padRequest({operation:'sampler',action:'clear',id:2});
            assert(clearPad2?.ok,'Sampler 2 clear after transforms accepted');
            await wait(s=>!s.samplers[2].hasClip&&s.samplers[2].state==='empty','Sampler 2 clears after transforms');
            await waitPad(2,d=>d.state==='empty'&&d.status==='EMPTY'&&d.actionDisabled&&d.reverseDisabled&&d.normalizeDisabled&&d.drawn===0,'Cleared transform pad restores disabled guard');
            assert.equal((await snapshot()).lastRequestId,baselineRequest,'Sampler REVERSE/NORMALIZE pointers never dispatch loop commands');
        }
        // Metadata + project open: save non-default names/volume/pan, mutate and
        // play the old take, then open the archive and reconcile metadata/old PCM.
        await click('#sampler-track-0 [data-sampler-action="0"]');
        await wait(s=>!s.samplers[0].playing&&!s.samplers[1].playing,'Stop both pads before metadata edits');
        await setPadValue('[data-sampler-name="0"]','Pad Left');
        await setPadValue('[data-sampler-param="volume"][data-sampler-id="0"]','0.42');
        await setPadValue('[data-sampler-param="pan"][data-sampler-id="0"]','4');
        let savedMeta=await wait(s=>s.samplers[0].name==='Pad Left'&&Math.abs(s.samplers[0].volume-0.42)<1e-6&&s.samplers[0].pan===4,'Saved non-default sampler 0 metadata accepted');
        await setPadValue('[data-sampler-name="1"]','Pad Right');
        await setPadValue('[data-sampler-param="volume"][data-sampler-id="1"]','0.55');
        await setPadValue('[data-sampler-param="pan"][data-sampler-id="1"]','8');
        savedMeta=await wait(s=>s.samplers[1].name==='Pad Right'&&Math.abs(s.samplers[1].volume-0.55)<1e-6&&s.samplers[1].pan===8,'Saved non-default sampler 1 metadata accepted');
        await waitPad(0,d=>d.name==='Pad Left'&&d.volume==='0.42'&&d.pan==='4','Pad 0 metadata reconciles before save');
        const projectPath=nodePath.join(samplerDir,'sampler-pointer.aionp');
        try{fs.unlinkSync(projectPath);}catch{}
        let saveReply=null;
        for(let n=0;n<60;++n){
            const current=await snapshot();
            saveReply=await evaluate(`AionNative.request(${JSON.stringify({operation:'project',action:'save',path:projectPath,overwrite:true,projectName:'Sampler Pointer',generation:current.generation,expiresAt:Date.now()+4000})})`);
            if(saveReply?.ok&&saveReply.queued)break;
            await delay(50);
        }
        assert(saveReply?.ok&&saveReply.queued,'Sampler pointer project save admitted: '+JSON.stringify(saveReply));
        const saved=await wait(s=>s.projectSaveState==='saved'&&!s.projectSaveBusy,'Sampler pointer project save completes',12000);
        assert(fs.existsSync(projectPath)&&fs.statSync(projectPath).size>44,'Sampler project archive written');
        // Mutate live state and make the old take audible before replacement.
        await setPadValue('[data-sampler-name="0"]','Live Old');
        await setPadValue('[data-sampler-param="volume"][data-sampler-id="0"]','0.9');
        await setPadValue('[data-sampler-param="pan"][data-sampler-id="0"]','10');
        await wait(s=>s.samplers[0].name==='Live Old'&&Math.abs(s.samplers[0].volume-0.9)<1e-6&&s.samplers[0].pan===10,'Live pre-open mutation accepted');
        await click('#sampler-track-0 [data-sampler-action="0"]');
        await wait(s=>s.samplers[0].playing&&s.outputPeak>0.02,'Old take audible before project open');
        await waitPad(0,d=>d.state==='playing'&&d.name==='Live Old'&&d.pan==='10','Live pre-open pad reconciles');
        const oldClip=await snapshot();
        let openReply=null;
        for(let n=0;n<80;++n){
            const current=await snapshot();
            const openRequest={operation:'project',action:'open',path:projectPath,replace:true,generation:current.generation,expiresAt:Date.now()+4000};
            openReply=await evaluate(`AionNative.request(${JSON.stringify(openRequest)})`);
            if(openReply?.ok&&openReply.queued)break;
            if(!String(openReply?.error||'').includes('settling'))break;
            await delay(50);
        }
        assert(openReply?.ok&&openReply.queued,'Sampler pointer project open admitted: '+JSON.stringify(openReply));
        await wait(s=>s.projectOpenState==='opened'&&!s.projectOpenBusy,'Sampler pointer project open completes',12000);
        const reopened=await wait(s=>s.samplers[0].hasClip&&s.samplers[0].name==='Pad Left'&&Math.abs(s.samplers[0].volume-0.42)<1e-6&&s.samplers[0].pan===4&&!s.samplers[0].playing&&s.samplers[1].hasClip&&s.samplers[1].name==='Pad Right'&&Math.abs(s.samplers[1].volume-0.55)<1e-6&&s.samplers[1].pan===8,'Project open restores sampler metadata and stops old take');
        assert(reopened.samplers[0].clipId!==oldClip.samplers[0].clipId,'Project open republishes restored sampler PCM with a fresh identity');
        assert(reopened.samplers[0].signalChain===''&&reopened.samplers[0].chain?.order===''&&reopened.samplers[1].signalChain===defaultSamplerChain&&reopened.samplers[1].chain?.order===defaultSamplerChain,'Project reopen preserves explicit empty and default sampler chains');
        let reopenedChainDom=null;
        for(let n=0;n<160;++n){
            reopenedChainDom=await evaluate(`(()=>{const dom=id=>{const root=document.getElementById('sampler-track-'+id);if(!root)return null;const q=s=>root.querySelector(s);const links=q('[data-sampler-fx-links="'+id+'"]');return {chain:q('[data-sampler-chain="'+id+'"]')?.value,letters:[...(links?.children||[])].map(h=>h.querySelector('input')?.dataset?.samplerFx),placed:[...(links?.children||[])].slice(1).every(h=>h.querySelector('button')?.dataset?.placed==='true'&&!h.querySelector('input')?.disabled)};};return {d0:dom(0),d1:dom(1)};})()`);
            if(reopenedChainDom.d0?.chain===''&&reopenedChainDom.d0.letters.length===1&&reopenedChainDom.d0.letters[0]==='reverse'&&reopenedChainDom.d1?.chain===defaultSamplerChain&&reopenedChainDom.d1.letters.join('')==='reverse'+defaultSamplerChain&&reopenedChainDom.d1.placed)break;
            await delay(40);
        }
        assert(reopenedChainDom?.d0?.chain===''&&reopenedChainDom.d0.letters.join('')==='reverse'&&reopenedChainDom.d1?.chain===defaultSamplerChain&&reopenedChainDom.d1.letters.join('')==='reverse'+defaultSamplerChain&&reopenedChainDom.d1.placed,'Reopened project repaints explicit empty and default sampler chain links: '+JSON.stringify(reopenedChainDom));
        await waitPad(0,d=>d.name==='Pad Left'&&d.volume==='0.42'&&d.pan==='4'&&d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY','Pad 0 reconciles restored metadata');
        await waitPad(1,d=>d.name==='Pad Right'&&d.volume==='0.55'&&d.pan==='8'&&d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY','Pad 1 reconciles restored metadata');
        const afterOpen=await capturePcm('restored project silence');
        assert(afterOpen.peakLeft<0.002&&afterOpen.peakRight<0.002,'Project open retires old sampler PCM: '+JSON.stringify({left:afterOpen.peakLeft,right:afterOpen.peakRight}));
        const final=await snapshot();
        assert.equal(JSON.stringify(final.tracks.map(t=>({waveformId:t.waveformId,length:t.length,state:t.state,undoCount:t.undoCount,redoCount:t.redoCount,muted:t.muted,solo:t.solo}))),baselineLoops,'Sampler pointer workflow never alters loop clip identity/history');
        assert.deepEqual(await evaluate('window.mouseErrors'),[],'No browser errors during sampler pointer workflow');
        assert.deepEqual(runtimeErrors,[],'No runtime exceptions during sampler pointer workflow');
        console.log('PASS: real '+process.argv[2]+'-sample pointer workflow loaded two native sampler WAVs through LOAD clicks, showed visible cancel/load-error/loaded pad feedback while keeping normal global status, observed play/stop/mute/solo isolation/pan and REVERSE/NORMALIZE pointer transforms with reconciled waveform/disabled guards and nonzero production PCM, preserved loop clip identity/history and project-open restored metadata while retiring old PCM');
        ws.close();return;
    }
    if(process.argv.includes('--tap-tempo-only')){
        const tapDom=()=>evaluate(`(()=>{const e=document.getElementById('tapTempo');return e?{status:e.dataset.status??'',bpm:Number(e.dataset.bpm??'NaN'),title:e.title,disabled:e.disabled,value:document.getElementById('bpmInput').value}:null;})()`);
        await parameter('#bpmInput',120);await wait(s=>s.syncBpm===120,'TAP fixture reset to 120 BPM');
        const before=await snapshot();
        assert(await evaluate(`!!document.getElementById('tapTempo')`),'Compact TAP control exists beside BPM');
        await click('#tapTempo');
        let first;
        for(let n=0;n<80;++n){first=await tapDom();if(first&&first.status==='armed')break;await delay(25);}
        assert.equal(first&&first.status,'armed','First real TAP click only arms');
        const afterFirst=await snapshot();
        assert.equal(afterFirst.syncBpm,before.syncBpm,'First TAP click leaves BPM unchanged');
        assert.equal(afterFirst.lastRequestId,before.lastRequestId,'First TAP click sends no loop command');
        for(let n=0;n<5;++n){await delay(500);await click('#tapTempo');}
        let applied;
        for(let n=0;n<100;++n){applied=await tapDom();if(applied&&applied.status==='applied')break;await delay(25);}
        assert.equal(applied&&applied.status,'applied','Real TAP clicks converge through the native estimator');
        const settled=await snapshot();
        assert.equal(settled.syncBpm,applied.bpm,'GUI TAP display and native BPM agree');
        assert(applied.bpm>=90&&applied.bpm<=150,'Measured clicks apply a plausible tempo: '+applied.bpm);
        assert.equal(settled.lastRequestId,before.lastRequestId,'TAP sequence sends no loop/transport command');
        assert.equal(settled.lastAppliedAction,before.lastAppliedAction);
        assert(!settled.rejected);
        for(let i=0;i<settled.tracks.length;++i)assert.equal(settled.tracks[i].state,before.tracks[i].state,'TAP click changes no loop state');
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);
        assert.deepEqual(runtimeErrors,[]);
        console.log(`PASS: actual 64 UI TAP first-click arm, ${applied.bpm} BPM convergence, native/GUI agreement and no accidental loop gestures`);
        ws.close();return;
    }
    if(process.argv.includes('--live-meter-only')){
        const meterValues=t=>[t.meterRmsLeft,t.meterRmsRight,t.meterPeakLeft,t.meterPeakRight];
        const meterDom=()=>evaluate(`(()=>{const e=document.getElementById('live_mm_vu_l_0');return {rms:e.style.getPropertyValue('--vu-rms'),peak:e.style.getPropertyValue('--vu-peak'),role:e.getAttribute('role'),disabled:e.getAttribute('aria-disabled'),now:e.getAttribute('aria-valuenow'),text:e.querySelector('.vu-readout')?.textContent};})()`);
        const mainMeterDom=()=>evaluate(`(()=>{const e=document.getElementById('loop-ascii-vu-0');return {text:e.textContent,role:e.getAttribute('role'),now:e.getAttribute('aria-valuenow'),alt:e.getAttribute('aria-valuetext'),title:e.title,clipped:e.classList.contains('ascii-vu-clipped'),color:e.style.color};})()`);
        const bothMeters=()=>evaluate(`(()=>{const main=document.getElementById('loop-ascii-vu-0'),live=document.getElementById('live_mm_vu_l_0');return {main:{text:main.textContent,role:main.getAttribute('role'),now:main.getAttribute('aria-valuenow'),alt:main.getAttribute('aria-valuetext'),title:main.title,clipped:main.classList.contains('ascii-vu-clipped'),color:main.style.color},live:{rms:live.style.getPropertyValue('--vu-rms'),peak:live.style.getPropertyValue('--vu-peak'),role:live.getAttribute('role'),now:live.getAttribute('aria-valuenow'),text:live.querySelector('.vu-readout')?.textContent}};})()`);
        const waitMain=async(predicate,label,timeout=7000)=>{const end=Date.now()+timeout;let value;while(Date.now()<end){value=await mainMeterDom();if(predicate(value))return value;await delay(25);}assert.fail(label+': '+JSON.stringify(value));};
        await mode('off');
        if(!(await snapshot()).autoPlayAfterRecord){await click('#autoPlayAfterRecord');await wait(s=>s.autoPlayAfterRecord,'LIVE meter auto-play fixture');}
        await click('.main-tab-btn:nth-child(4)');
        assert.equal(await evaluate(`document.querySelectorAll('#live-loops-container > .loop').length`),20,'LIVE meter uses the original twenty loop cards');
        await exactlyOne(()=>click('#live-loop-0 .loop-header'),'LIVE meter records');await state('recording');
        await delay(300);
        await exactlyOne(()=>click('#live-loop-0 .loop-header'),'LIVE meter finishes');
        await wait(s=>s.tracks[0].state==='playing','LIVE meter captured PCM plays');
        const measured=await wait(s=>{const t=s.tracks[0],v=meterValues(t);return v.every(Number.isFinite)&&v.every(value=>value>=0)&&Math.max(t.meterRmsLeft,t.meterRmsRight)>0.001&&Math.max(t.meterPeakLeft,t.meterPeakRight)>0.001;},'LIVE meter publishes nonzero native stereo measurements');
        let ui=await meterDom();
        assert.equal(ui.role,'meter');assert.equal(ui.disabled,null,'Native LIVE meter is enabled');assert(parseFloat(ui.rms)>0,'LIVE meter fill follows native RMS');assert(parseFloat(ui.peak)>0,'LIVE meter held peak is visible');assert(Number.isFinite(Number(ui.now)),'LIVE meter exposes a finite dB readout');
        console.log('LIVE meter evidence '+JSON.stringify({block:process.argv[2],frame:measured.frame,rms:[measured.tracks[0].meterRmsLeft,measured.tracks[0].meterRmsRight],peak:[measured.tracks[0].meterPeakLeft,measured.tracks[0].meterPeakRight],dom:ui}));
        // The main ASCII row is the same native projection in its original
        // twenty-cell text form; observe it on the visible main view.
        await click('.main-tab-btn:nth-child(1)');
        const visibleMain=await waitMain(value=>/[|]/.test(value.text)&&/[\^!]/.test(value.text),'Main ASCII meter shows captured PCM bars and a held peak');
        assert.equal(visibleMain.text.length,20,'Main ASCII meter keeps the twenty-cell width');
        assert.equal(visibleMain.role,'meter');assert(Number.isFinite(Number(visibleMain.now)),'Main ASCII meter exposes a finite dB readout');assert(visibleMain.title.includes('RMS')&&visibleMain.title.includes('held peak')&&visibleMain.title.includes('CLIP'),'Main ASCII meter describes the RMS/peak/clip markers');
        let both;const parityDeadline=Date.now()+3000;
        do{both=await bothMeters();if(both.main.now===both.live.now)break;await delay(25);}while(Date.now()<parityDeadline);
        assert.equal(both.main.now,both.live.now,'Main and LIVE meters project the same native held peak');
        const transport=await snapshot();
        assert.equal(transport.tracks[0].state,'playing');
        const clip=await evaluate(`(()=>{const e=document.getElementById('loop-ascii-vu-0');AionRenderAsciiLoopMeter(e,{rmsPercent:100,peakPercent:100,peakDb:0,peak:1,clipped:true});const injected={text:e.textContent,alt:e.getAttribute('aria-valuetext'),clipped:e.classList.contains('ascii-vu-clipped'),color:e.style.color,title:e.title};AionRenderAsciiLoopMeter(e,{rmsPercent:0,peakPercent:0,peakDb:-60,peak:0,clipped:false});return {injected,recovered:e.textContent};})()`);
        assert.equal(clip.injected.text.length,20);assert.equal(clip.injected.text[19],'!','Synthetic full-scale injection shows the latched clip marker');assert.equal(clip.injected.alt,'CLIP');assert(clip.injected.clipped);assert(['#ff8585','rgb(255, 133, 133)'].includes(clip.injected.color),'Clip marker uses the existing red cue: '+clip.injected.color);assert(clip.injected.title.includes('CLIP'));
        assert.equal(clip.recovered,' '.repeat(20),'Main ASCII meter recovers after the clip injection');
        const afterMeter=await snapshot();
        assert.equal(afterMeter.lastRequestId,transport.lastRequestId,'Meter rendering and injection never send a transport command');
        for(const field of ['state','length','waveformId','undoCount','redoCount'])assert.equal(afterMeter.tracks[0][field],transport.tracks[0][field],'Meter rendering preserves '+field);
        console.log('Main ASCII meter evidence '+JSON.stringify({block:process.argv[2],frame:transport.frame,native:[transport.tracks[0].meterRmsLeft,transport.tracks[0].meterRmsRight,transport.tracks[0].meterPeakLeft,transport.tracks[0].meterPeakRight],main:both.main,live:both.live,clip:clip.injected}));
        await click('.main-tab-btn:nth-child(4)');
        await exactlyOne(()=>click('#live_mm_mute_l_0'),'LIVE meter mute');await wait(s=>s.tracks[0].muted,'LIVE meter mute reaches native audio owner');
        await wait(s=>{const t=s.tracks[0],v=meterValues(t);return v.every(value=>value===0);},'LIVE meter RMS and held peak decay after mute',7000);
        ui=await meterDom();assert.equal(ui.rms,'0.0%');assert.equal(ui.peak,'0.0%');assert.equal(ui.now,'-60.0');
        const mutedMain=await waitMain(value=>value.text===' '.repeat(20)&&value.now==='-60.0'&&value.alt==='−∞ dBFS','Main ASCII meter clears after mute');
        assert.equal(mutedMain.text.length,20);
        await exactlyOne(()=>click('#live_mm_mute_l_0'),'LIVE meter unmute');await wait(s=>!s.tracks[0].muted,'LIVE meter unmute reaches native audio owner');
        await wait(s=>Math.max(s.tracks[0].meterRmsLeft,s.tracks[0].meterRmsRight)>0.001,'LIVE meter recovers after unmute');
        await waitMain(value=>/[|]/.test(value.text),'Main ASCII meter recovers after unmute');
        await exactlyOne(()=>click('#live_mm_solo_l_1'),'LIVE meter solo empty loop');await wait(s=>s.tracks[1].solo,'LIVE meter solo reaches native audio owner');
        await wait(s=>{const t=s.tracks[0],v=meterValues(t);return v.every(value=>value===0);},'LIVE meter follows per-loop solo routing',7000);
        await waitMain(value=>value.text===' '.repeat(20),'Main ASCII meter follows per-loop solo routing');
        await exactlyOne(()=>click('#live_mm_solo_l_1'),'LIVE meter release solo');await wait(s=>!s.tracks[1].solo,'LIVE meter solo release reaches native audio owner');
        await wait(s=>Math.max(s.tracks[0].meterRmsLeft,s.tracks[0].meterRmsRight)>0.001,'LIVE meter recovers after solo release');
        await exactlyOne(()=>click('#live-loop-0 .loop-header'),'LIVE meter stop');await state('stopped');
        await wait(s=>{const t=s.tracks[0],v=meterValues(t);return v.every(value=>value===0);},'LIVE meter clears after stop',7000);
        ui=await meterDom();assert.equal(ui.rms,'0.0%');assert.equal(ui.peak,'0.0%');
        await waitMain(value=>value.text===' '.repeat(20),'Main ASCII meter clears after stop');
        await click('.main-tab-btn:nth-child(1)');await exactlyOne(()=>click('#loop-0 .loop-track-delete'),'LIVE meter clear source');await state('empty');
        const cleared=await snapshot();assert.deepEqual(meterValues(cleared.tracks[0]),[0,0,0,0],'Clear resets the transient strip meter immediately');
        assert.equal((await waitMain(value=>value.text===' '.repeat(20),'Main ASCII meter clears with the deleted source')).alt,'−∞ dBFS');
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: actual LIVE/main meters render native stereo RMS/held peak, 20-cell ASCII, clip/silence/recovery, shared projection and unchanged transport at '+process.argv[2]);
        ws.close();return;
    }
    if(process.argv.includes('--waveform-repaint-only')){
        const baseline=process.env.AION_WAVEFORM_BASELINE==='1';
        const rpc=operation=>evaluate(`AionNative.request(${JSON.stringify(operation)})`);
        for(const [id,value] of [['masterGain',0],['autoPlayAfterRecord',0],['countInAudio',0],['countInVisual',0],['metronomeVolume',0],['syncBpm',120],['syncBars',1],['syncNum',4],['syncMode',1]])assert((await rpc({operation:'setParameter',id,value})).ok,id);
        await wait(s=>s.tracks.every(t=>t.state==='empty'),'Waveform repaint probe starts empty');
        await evaluate(`(()=>{
            const original=AionDrawWaveform;
            window.waveRepaintProbe={draws:{},playheadChanges:0,original};
            window.AionDrawWaveform=function(cvs){const draws=window.waveRepaintProbe.draws;draws[cvs.id]=(draws[cvs.id]||0)+1;return original.apply(this,arguments);};
            window.waveRepaintProbe.observer=new MutationObserver(()=>{window.waveRepaintProbe.playheadChanges++;});
            window.waveRepaintProbe.observer.observe(document.getElementById('playhead'),{attributes:true,attributeFilter:['style']});
        })()`);
        const probe=()=>evaluate('({draws:{...window.waveRepaintProbe.draws},playheadChanges:window.waveRepaintProbe.playheadChanges,playhead:document.getElementById("playhead").style.left})');
        const pixels=id=>evaluate(`(()=>{const c=document.getElementById(${JSON.stringify(id)}),ctx=c.getContext('2d');const d=ctx.getImageData(0,0,c.width,c.height).data;let drawn=0;for(let i=3;i<d.length;i+=4)if(d[i])drawn++;return {drawn,total:d.length/4,width:c.width,height:c.height,clientWidth:c.clientWidth,clientHeight:c.clientHeight,dpr:devicePixelRatio};})()`);
        const settle=async()=>{await delay(400);await evaluate('window.waveRepaintProbe.draws={};window.waveRepaintProbe.playheadChanges=0');};
        const measure=async label=>{
            const before=await probe();await delay(1400);const after=await probe();
            return {label,rowDraws:(after.draws['loop-wave-0']||0)-(before.draws['loop-wave-0']||0),totalDraws:Object.keys(after.draws).reduce((sum,key)=>sum+(after.draws[key]||0),0),playheadChanges:after.playheadChanges,playhead:after.playhead,pixel:await pixels('loop-wave-0')};
        };
        const resized=async(width,previous,start)=>{
            await call('Emulation.setDeviceMetricsOverride',{width,height:900,deviceScaleFactor:1,mobile:false});
            let observed;
            for(let n=0;n<80;++n){observed=await pixels('loop-wave-0');const draws=(await probe()).draws['loop-wave-0']||0;if(observed.clientWidth!==previous.clientWidth&&observed.width===Math.round(observed.clientWidth*observed.dpr)&&draws>start)break;await delay(50);}
            assert.notEqual(observed.clientWidth,previous.clientWidth,'Resize changed the canvas logical width');
            assert.equal(observed.width,Math.round(observed.clientWidth*observed.dpr),'Resize redrew at the new backing width');
            return observed;
        };
        await settle();
        const empty=await measure('empty');
        const emptyPixel=await pixels('loop-wave-0');
        assert.equal(emptyPixel.drawn,0,'Empty canvas has no visible waveform');
        const resizedEmpty=await resized(1000,emptyPixel,(await probe()).draws['loop-wave-0']||0);
        assert.equal(resizedEmpty.drawn,0,'Resized empty canvas stays visibly clear');
        await call('Emulation.clearDeviceMetricsOverride');await delay(300);

        const started=await snapshot();
        assert((await rpc({operation:'loop',action:'record',track:0,generation:started.generation,expiresAt:Date.now()+4000})).ok,'Native record accepted');
        await wait(s=>s.tracks[0].state==='recording','Waveform probe records real synthetic PCM');
        await delay(400);
        const finishing=await snapshot();
        const finishStart=(await probe()).draws['loop-wave-0']||0;
        assert((await rpc({operation:'loop',action:'finish',track:0,generation:finishing.generation,expiresAt:Date.now()+4000})).ok,'Native finish accepted');
        const captured=await wait(s=>s.tracks[0].state==='stopped'&&s.tracks[0].waveformId>0&&s.tracks[0].length>0,'Waveform probe stops with committed PCM');
        let stoppedPixel;
        for(let n=0;n<80;++n){stoppedPixel=await pixels('loop-wave-0');if(stoppedPixel.drawn>0&&((await probe()).draws['loop-wave-0']||0)>finishStart)break;await delay(50);}
        assert(stoppedPixel.drawn>0,'New stopped PCM visibly repaints the canvas');
        await settle();
        const stopped=await measure('stopped');
        assert(stopped.pixel.drawn>0,'Unchanged stopped waveform stays visibly painted');
        const resizedStopped=await resized(900,stopped.pixel,(await probe()).draws['loop-wave-0']||0);
        assert(resizedStopped.drawn>0,'Resize repaints the stopped waveform visibly');
        await call('Emulation.clearDeviceMetricsOverride');await delay(300);

        const clearing=await snapshot();
        const clearStart=(await probe()).draws['loop-wave-0']||0;
        assert((await rpc({operation:'loop',action:'clear',track:0,generation:clearing.generation,expiresAt:Date.now()+4000})).ok,'Native clear accepted');
        await wait(s=>s.tracks[0].state==='empty','Waveform probe clears the stopped loop');
        let clearedPixel;
        for(let n=0;n<80;++n){clearedPixel=await pixels('loop-wave-0');if(clearedPixel.drawn===0&&((await probe()).draws['loop-wave-0']||0)>clearStart)break;await delay(50);}
        assert.equal(clearedPixel.drawn,0,'Clear visibly erases the old waveform');
        await settle();
        const cleared=await measure('cleared');
        console.log(JSON.stringify({block:process.argv[2],mode:baseline?'baseline':'guard',captured:{length:captured.tracks[0].length,waveformId:captured.tracks[0].waveformId},empty,stopped,cleared,resizedEmpty,resizedStopped},null,2));
        if(baseline){
            assert(empty.rowDraws>=empty.playheadChanges-1,'Baseline repeats the empty draw on every refresh');
            assert(stopped.rowDraws>=stopped.playheadChanges-1,'Baseline repeats the stopped draw on every refresh');
        }else{
            assert.equal(empty.rowDraws,0,'Unchanged empty rows must skip canvas work');
            assert(empty.playheadChanges>=8,'Frontend refresh continues while empty rows are skipped');
            assert.equal(stopped.rowDraws,0,'Unchanged stopped rows must skip canvas work');
            assert(stopped.playheadChanges>=8,'Frontend refresh continues while stopped rows are skipped');
            assert.equal(cleared.rowDraws,0,'Cleared empty rows skip repaint again');
            assert(cleared.playheadChanges>=8,'Frontend refresh continues after clear');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log(baseline
            ? 'BASELINE: actual WebView2 pre-guard repeated empty/stopped waveform draws on every refresh while visible clear/record/resize recovery stayed intact at '+process.argv[2]
            : 'PASS: actual WebView2 waveform repaint guard skips unchanged empty/stopped rows while visible clear/new-PCM/resize recovery, refresh ticks, clip identity and native PCM remain intact at '+process.argv[2]);
        ws.close();return;
    }
    if(process.argv.includes('--early-speed-only')){
        for(const [id,value] of [['masterGain',1],['inputMonitor',0],['autoPlayAfterRecord',1],['metronomeVolume',0],['countInAudio',0],['countInVisual',0]])assert((await evaluate(`AionNative.request(${JSON.stringify({operation:'setParameter',id,value})})`)).ok);
        await parameter('#bpmInput',120);await parameter('#numBars',1);await parameter('#timeSigNum',4);await mode('static');
        await click('#loop-action-0');await state('recording');const captured=await state('playing');assert.equal(captured.tracks[0].length,96000,'Original two-second STATIC source');
        await wait(s=>s.outputPeak>.02,'Original static PCM');await pendingStopDisplay();await earlySpeed();await earlyRetrigger();
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);ws.close();return;
    }
    if(process.argv.includes('--pending-rtrg-only')){
        const fs=require('node:fs'),path=require('node:path');
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);await wait(s=>s.masterGain===1,'RTRG audible master');await mode('off');
        for(const id of [0,1]){await click('#loop-action-'+id);await state('recording',id);await delay(300);await click('#loop-action-'+id);await state('playing',id);await click('#native-stop-all');await state('stopped',id);}
        await evaluate(`(()=>{for(const text of ['RTRG','MULT','NORM','UNDO','REDO','GO','1/2'])[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===text).id='pending-rtrg-'+text.replace('/','-');})()`);
        const rendered=async selector=>{for(let n=0;n<180;++n){if(await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled;})()`))return;await delay(40);}assert.fail('RTRG control not rendered/enabled: '+selector);};
        const rpc=async action=>{const result=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'loop',action:${JSON.stringify(action)},track:0,generation:s.generation,expiresAt:Date.now()+3000,value:0});})()`);assert(result.ok,JSON.stringify(result));};
        for(const scenario of ['unborn','queued-stop','stopping','multiply-stop','norm-stop','history-stop','stut-stop','reverse-speed','merge-stop','finalizing']){
            await mode('off');if(scenario==='history-stop'){await rendered('#pending-rtrg-MULT');await exactlyOne(()=>click('#pending-rtrg-MULT'),'History seed');await state('stopped');}
            await parameter('#numBars',8);await parameter('#timeSigNum',1);await parameter('#bpmInput',60);await mode('static');await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Early eight-second RTRG grid',14000);
            if(!['unborn','queued-stop'].includes(scenario))await mode('off');await click('#loop-action-0');await state(['unborn','queued-stop'].includes(scenario)?'queued':'playing');
            let oldDeadline;
            if(scenario==='unborn'){const queued=await snapshot();assert(!queued.tracks[0].queuedSourceReady);oldDeadline=queued.tracks[0].scheduledFrame;}
            else if(scenario==='queued-stop'){fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');await wait(s=>s.tracks[0].queuedSourceReady,'Construct old queued graph');await rpc('stop');const queued=await wait(s=>s.tracks[0].stopPending,'Old queued STOP');oldDeadline=queued.tracks[0].scheduledFrame;}
            else{
                if(scenario==='stut-stop'){await rpc('stutterStart');await wait(s=>s.tracks[0].stuttering,'Held old fragment');}
                if(scenario==='reverse-speed'){await click('#loop-0-reverse');await click('#pending-rtrg-1-2');await wait(s=>s.tracks[0].playbackRate===.5,'Original half-speed pointer');}
                await mode('static');await click('#loop-action-0');const stopping=await state('stopping');oldDeadline=stopping.tracks[0].scheduledFrame;
                if(scenario==='multiply-stop'){await rendered('#pending-rtrg-MULT');await exactlyOne(()=>click('#pending-rtrg-MULT'),'MULT before RTRG');await wait(s=>s.tracks[0].length===stopping.tracks[0].length*2&&s.tracks[0].state==='stopping','Doubled stopping storage');}
                if(scenario==='norm-stop'){await rendered('#pending-rtrg-NORM');await exactlyOne(()=>click('#pending-rtrg-NORM'),'NORM before RTRG');await wait(s=>s.tracks[0].waveformId!==stopping.tracks[0].waveformId&&s.tracks[0].state==='stopping','Normalized stopping storage');}
                if(scenario==='history-stop')for(const action of ['UNDO','REDO']){await rendered('#pending-rtrg-'+action);await exactlyOne(()=>click('#pending-rtrg-'+action),'History before RTRG '+action);await state('stopping');}
                if(scenario==='merge-stop'){await parameter('#merge-src-0','1');await rendered('#pending-rtrg-GO');await exactlyOne(()=>click('#pending-rtrg-GO'),'MERGE before RTRG');await wait(s=>s.tracks[0].waveformId!==stopping.tracks[0].waveformId&&s.tracks[0].state==='stopping','Merged stopping storage');}
            }
            let before=await snapshot();
            if(scenario==='finalizing'){
                fs.writeFileSync(path.join(pcmDirectory,'pause-after-finalizing'),'1');for(let n=0;n<100&&fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing'));++n)await delay(10);assert(!fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing')));
                await click('#pending-rtrg-MULT');await wait(s=>s.tracks[0].state==='finalizing','Real MULT worker pending');for(let n=0;n<100&&!fs.existsSync(path.join(pcmDirectory,'audio-paused'));++n)await delay(10);assert(fs.existsSync(path.join(pcmDirectory,'audio-paused')));
                before=await snapshot();await evaluate('document.activeElement?.blur()');await call('Input.dispatchKeyEvent',{type:'keyDown',key:'/',code:'Slash',windowsVirtualKeyCode:191});await call('Input.dispatchKeyEvent',{type:'keyUp',key:'/',code:'Slash',windowsVirtualKeyCode:191});await delay(80);assert.equal((await snapshot()).lastRequestId,before.lastRequestId,'RTRG waits in actual GUI FIFO while worker result is unaccepted');
                fs.writeFileSync(path.join(pcmDirectory,'resume-audio'),'1');await wait(s=>s.tracks[0].state==='playing'&&s.tracks[0].length===before.tracks[0].length*2&&!s.tracks[0].scheduledFrame,'Deferred key RTRG uses committed MULT');before=await snapshot();
            }else{
                await rendered('#pending-rtrg-RTRG');await exactlyOne(()=>click('#pending-rtrg-RTRG'),'Actual '+scenario+' RTRG');
                const fresh=await state('playing');for(const field of ['length','waveformId','undoCount','redoCount'])assert.equal(fresh.tracks[0][field],before.tracks[0][field],'RTRG preserves '+field);assert(!fresh.tracks[0].scheduledFrame&&!fresh.tracks[0].phaseApplyFrame&&!fresh.tracks[0].stuttering);
                if(scenario==='stopping')for(let n=0;n<2;++n)await exactlyOne(()=>click('#pending-rtrg-RTRG'),'Following healthy repeated RTRG');
            }
            await wait(s=>s.outputPeak>.01,'Fresh RTRG audible PCM');const fresh=await snapshot();await wait(s=>s.frame>oldDeadline+4800,'Old queue/STOP/teardown deadline passed',14000);
            const survived=await snapshot();assert.equal(survived.tracks[0].state,'playing',scenario+' survives obsolete timer');assert.equal(survived.tracks[0].sourceRevision,fresh.tracks[0].sourceRevision,scenario+' has no late source restart');assert(!survived.tracks[0].scheduledFrame&&!survived.tracks[0].stuttering);assert.equal(survived.tracks[0].waveformId,fresh.tracks[0].waveformId);await wait(s=>s.outputPeak>.01,'Old cleanup cannot silence fresh graph');
            await click('#native-stop-all');await state('stopped');console.log('PASS: RTRG actual UI scenario '+scenario+' at '+process.argv[2]);
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);ws.close();return;
    }
    if(process.argv.includes('--queued-stop-multiply-only')){
        const fs=require('node:fs'),path=require('node:path');
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);await wait(s=>s.masterGain===1,'Queued STOP MULT audible master');await mode('off');
        await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');await click('#native-stop-all');await state('stopped');
        await evaluate(`(()=>{for(const text of ['MULT','UNDO','REDO'])[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===text).id='queued-stop-'+text;})()`);
        const rendered=async selector=>{for(let n=0;n<180;++n){if(await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled;})()`))return;await delay(40);}assert.fail('Queued STOP control not rendered/enabled: '+selector);};
        for(const reverse of [false,true]){
            await mode('off');if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');await parameter('#numBars',4);await parameter('#timeSigNum',1);await parameter('#bpmInput',60);await mode('static');
            await wait(s=>s.gridPosition>.02&&s.gridPosition<.12,'Early four-second queued STOP grid',12000);await click('#loop-action-0');await state('queued');fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');
            await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady,'Queued STOP constructed source');
            // The main queued button is CANCEL. Explicit scheduled STOP uses
            // the same production RPC as CLI loop stop, then MULT is a real click.
            await exactlyOne(()=>evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const r=await AionNative.request({operation:'loop',action:'stop',track:0,generation:s.generation,expiresAt:Date.now()+3000,value:0});if(!r.ok)throw Error(JSON.stringify(r));})()`),'Explicit queued scheduled STOP');
            const before=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].stopPending,'Pending STOP before queued start');assert.equal(before.outputPeak,0);
            await rendered('#queued-stop-MULT');await exactlyOne(()=>click('#queued-stop-MULT'),'Trusted queued STOP MULT');
            const doubled=await wait(s=>s.tracks[0].length===before.tracks[0].length*2&&s.tracks[0].state==='queued','Queued STOP MULT commits stored PCM');
            assert.equal(doubled.outputPeak,0);assert.equal(doubled.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert.equal(doubled.tracks[0].sourceRevision,before.tracks[0].sourceRevision);assert(doubled.tracks[0].stopPending);assert(!doubled.tracks[0].stutterClock);assert.equal(doubled.tracks[0].undoCount,before.tracks[0].undoCount+1);
            const stopped=await state('stopped');assert.equal(stopped.tracks[0].waveformId,doubled.tracks[0].waveformId);assert.equal(stopped.tracks[0].scheduledFrame,0);await wait(s=>s.frame>=before.tracks[0].scheduledFrame&&s.outputPeak===0,'Original grid and STOP cannot revive doubled source');
            await rendered('#queued-stop-UNDO');await exactlyOne(()=>click('#queued-stop-UNDO'),'Queued STOP MULT Undo');await wait(s=>s.tracks[0].waveformId===before.tracks[0].waveformId,'Undo exact stored identity');
            await rendered('#queued-stop-REDO');await exactlyOne(()=>click('#queued-stop-REDO'),'Queued STOP MULT Redo');await wait(s=>s.tracks[0].waveformId===doubled.tracks[0].waveformId,'Redo exact doubled identity');
            await mode('off');await click('#loop-action-0');await state('playing');await wait(s=>s.outputPeak>.02,'Next PLAY uses doubled stored PCM');await click('#native-stop-all');await state('stopped');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);console.log('PASS: actual queued STOP MULT pointer, silent original start/STOP, source/length/history, exact Undo/Redo identities and next audible PLAY at '+process.argv[2]);ws.close();return;
    }
    if(process.argv.includes('--stopping-multiply-only')){
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'Stopping MULT audible master');await mode('off');
        await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');await click('#native-stop-all');await state('stopped');
        await evaluate(`(()=>{for(const text of ['UNDO','REDO','MULT','NORM'])[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===text).id='stopping-mult-'+text;})()`);
        const rendered=async selector=>{for(let n=0;n<180;++n){if(await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled;})()`))return;await delay(40);}assert.fail('MULT control not rendered/enabled: '+selector);};
        for(const reverse of [false,true]){
            await mode('off');if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await click('#loop-action-0');await state('playing');await parameter('#numBars',64);await parameter('#timeSigNum',1);await parameter('#bpmInput',120);await mode('static');
            await click('#loop-action-0');const before=await state('stopping');await rendered('#stopping-mult-MULT');await exactlyOne(()=>click('#stopping-mult-MULT'),'Trusted stopping MULT');
            const doubled=await wait(s=>s.tracks[0].state==='stopping'&&s.tracks[0].length===before.tracks[0].length*2,'Stopping MULT doubles without input capture');
            assert.equal(doubled.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert.equal(doubled.tracks[0].undoCount,before.tracks[0].undoCount+1);assert(doubled.tracks[0].stutterClock);assert.equal(doubled.tracks[0].sourceRevision,before.tracks[0].sourceRevision);
            await wait(s=>s.outputPeak>.02,'Stopping MULT retains audible PCM');
            await rendered('#stopping-mult-UNDO');await exactlyOne(()=>click('#stopping-mult-UNDO'),'Undo stopping MULT');await wait(s=>s.tracks[0].waveformId===before.tracks[0].waveformId,'MULT undo exact storage');
            await rendered('#stopping-mult-REDO');await exactlyOne(()=>click('#stopping-mult-REDO'),'Redo stopping MULT');await wait(s=>s.tracks[0].waveformId===doubled.tracks[0].waveformId,'MULT redo exact storage');
            await rendered('#stopping-mult-NORM');await exactlyOne(()=>click('#stopping-mult-NORM'),'Normalize doubled stopping storage');await wait(s=>s.tracks[0].state==='stopping'&&s.tracks[0].waveformId!==doubled.tracks[0].waveformId,'NORM commits after stopping MULT');
            assert.equal((await snapshot()).tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);await click('#native-stop-all');await state('stopped');
        }
        await mode('off');await parameter('#numBars',1);await parameter('#bpmInput',30);await click('#loop-action-0');await state('playing');await mode('static');
        await wait(s=>s.gridPosition>.05&&s.gridPosition<.15,'Early natural MULT STOP grid',12000);await click('#loop-action-0');const deadline=await state('stopping');
        await rendered('#stopping-mult-MULT');await exactlyOne(()=>click('#stopping-mult-MULT'),'MULT before natural STOP');await wait(s=>s.tracks[0].length===deadline.tracks[0].length*2,'Natural STOP doubled storage');
        const stopped=await state('stopped');assert.equal(stopped.tracks[0].scheduledFrame,0);assert(!stopped.tracks[0].stutterClock);await wait(s=>s.frame>=deadline.tracks[0].scheduledFrame&&s.outputPeak===0,'Original STOP silences retained MULT source');
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);console.log('PASS: original MULT/Undo/Redo/NORM pointers during scheduled STOP, waveform/length/history/source/clock/deadline and natural PCM silence at '+process.argv[2]);ws.close();return;
    }
    if(process.argv.includes('--queued-stop-history-only')){
        const fs=require('node:fs'),path=require('node:path');
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);await wait(s=>s.masterGain===1,'Queued history audible master');await mode('off');
        await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'loop',action:'overdub',track:0,generation:s.generation,expiresAt:Date.now()+3000,value:0});})()`);await state('overdubbing');await delay(150);await click('#loop-action-0');await state('playing');await click('#native-stop-all');await state('stopped');
        await evaluate(`(()=>{for(const text of ['UNDO','REDO','MULT'])[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===text).id='queued-history-'+text;})()`);
        const rendered=async selector=>{for(let n=0;n<180;++n){if(await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled;})()`))return;await delay(40);}assert.fail('Queued history control not enabled: '+selector);};
        await rendered('#queued-history-MULT');await exactlyOne(()=>click('#queued-history-MULT'),'Queued history length-changing seed');await state('stopped');
        for(const reverse of [false,true])for(const global of [false,true]){
            await mode('off');if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');await parameter('#numBars',8);await parameter('#timeSigNum',1);await parameter('#bpmInput',60);await mode('static');
            await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Early eight-second history grid',14000);await click('#loop-action-0');await state('queued');fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');await wait(s=>s.tracks[0].queuedSourceReady,'History constructed source');
            await exactlyOne(()=>evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'loop',action:'stop',track:0,generation:s.generation,expiresAt:Date.now()+3000,value:0});})()`),'Explicit queued history STOP');
            const before=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].stopPending,'Queued history with pending STOP');const undo=global?'#btnGlobalUndo':'#queued-history-UNDO',redo=global?'#btnGlobalRedo':'#queued-history-REDO';
            for(const action of [undo,redo,undo]){
                await rendered(action);await exactlyOne(()=>click(action),'Trusted queued STOP '+action);
                const after=await wait(s=>s.tracks[0].length===(action===redo?before.tracks[0].length:before.tracks[0].length/2),'Queued history stored length');
                assert.equal(after.tracks[0].state,'queued');assert(after.tracks[0].stopPending);assert(!after.tracks[0].stutterClock);assert.equal(after.outputPeak,0);
                assert.equal(after.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert.equal(after.tracks[0].sourceRevision,before.tracks[0].sourceRevision);assert.equal(after.tracks[0].undoCount,before.tracks[0].undoCount-(action===redo?0:1));assert.equal(after.tracks[0].redoCount,action===redo?0:1);
                if(action===redo)assert.equal(after.tracks[0].waveformId,before.tracks[0].waveformId);
            }
            const undone=await snapshot();await wait(s=>s.tracks[0].state==='stopped'&&s.frame>before.tracks[0].scheduledFrame+4800&&s.outputPeak===0,'Queued history original STOP and cleanup',14000);
            await mode('off');await click('#loop-action-0');await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>.02,'Next PLAY uses restored history PCM');assert.equal((await snapshot()).tracks[0].waveformId,undone.tracks[0].waveformId);await click('#native-stop-all');await state('stopped');
            await rendered(redo);await exactlyOne(()=>click(redo),'Restore fixture stored history');await wait(s=>s.tracks[0].waveformId===before.tracks[0].waveformId,'Restore exact history identity');
            console.log('PASS: queued STOP history pointers reverse='+reverse+' global='+global+' at '+process.argv[2]);
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);ws.close();return;
    }
    if(process.argv.includes('--stopping-history-only')){
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'Stopping history audible master');await mode('off');
        await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'loop',action:'overdub',track:0,generation:s.generation,expiresAt:Date.now()+3000,value:0});})()`)).ok);
        await state('overdubbing');await delay(150);await click('#loop-action-0');await state('playing');await click('#native-stop-all');await state('stopped');
        await evaluate(`(()=>{for(const text of ['UNDO','REDO','MULT'])[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===text).id='stopping-history-'+text;})()`);
        await exactlyOne(()=>click('#stopping-history-MULT'),'History length-changing seed');await wait(s=>s.tracks[0].state==='stopped'&&s.tracks[0].undoCount===2,'Original/global history seed');
        const rendered=async selector=>{for(let n=0;n<180;++n){if(await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled;})()`))return;await delay(40);}assert.fail('History control not rendered/enabled: '+selector);};
        for(const reverse of [false,true])for(const global of [false,true]){
            await mode('off');if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await click('#loop-action-0');await state('playing');await parameter('#numBars',64);await parameter('#timeSigNum',1);await parameter('#bpmInput',120);await mode('static');
            await click('#loop-action-0');const before=await state('stopping');
            const undo=global?'#btnGlobalUndo':'#stopping-history-UNDO',redo=global?'#btnGlobalRedo':'#stopping-history-REDO';
            await rendered(undo);await exactlyOne(()=>click(undo),'Trusted stopping Undo');const after=await wait(s=>s.tracks[0].state==='stopping'&&s.tracks[0].waveformId!==before.tracks[0].waveformId,'Stopping Undo commits storage');
            assert.equal(after.tracks[0].length,before.tracks[0].length/2);assert.equal(after.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert.equal(after.tracks[0].undoCount,before.tracks[0].undoCount-1);assert.equal(after.tracks[0].redoCount,1);assert(after.tracks[0].stutterClock);
            await wait(s=>s.outputPeak>.02,'Undo retains audible old source');await rendered(redo);await exactlyOne(()=>click(redo),'Trusted stopping Redo');
            const restored=await wait(s=>s.tracks[0].waveformId===before.tracks[0].waveformId,'Stopping Redo restores exact identity');assert.equal(restored.tracks[0].state,'stopping');assert.equal(restored.tracks[0].length,before.tracks[0].length);assert.equal(restored.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert.equal(restored.tracks[0].redoCount,0);
            await click('#native-stop-all');await state('stopped');
        }
        await mode('off');await parameter('#numBars',1);await parameter('#bpmInput',30);await click('#loop-action-0');await state('playing');await mode('static');
        await wait(s=>s.gridPosition>.05&&s.gridPosition<.15,'Early natural history STOP grid',12000);await click('#loop-action-0');const deadline=await state('stopping');
        await rendered('#stopping-history-UNDO');await exactlyOne(()=>click('#stopping-history-UNDO'),'History before natural STOP');const stopped=await state('stopped');assert.equal(stopped.tracks[0].scheduledFrame,0);assert(!stopped.tracks[0].stutterClock);assert.equal(stopped.tracks[0].length,deadline.tracks[0].length/2);
        await wait(s=>s.frame>=deadline.tracks[0].scheduledFrame&&s.outputPeak===0,'Original STOP silences actual history source');
        await rendered('#btnGlobalRedo');await exactlyOne(()=>click('#btnGlobalRedo'),'Restore global history after natural STOP');await state('stopped');
        await parameter('#numBars',64);await parameter('#bpmInput',120);
        for(const constructed of [false,true]){
            await mode('static');await click('#loop-action-0');await state('queued');
            if(constructed)require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'early-source-start'),'1');
            const queued=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady===constructed,'Global queued history source readiness');
            await rendered('#btnGlobalUndo');await exactlyOne(()=>click('#btnGlobalUndo'),'Trusted queued global Undo');
            const undone=await wait(s=>s.tracks[0].length===queued.tracks[0].length/2,'Global queued Undo length');assert.equal(undone.outputPeak,0);if(!constructed)assert.equal(undone.tracks[0].scheduledFrame,queued.tracks[0].scheduledFrame);
            await rendered('#btnGlobalRedo');await exactlyOne(()=>click('#btnGlobalRedo'),'Trusted queued global Redo');await wait(s=>s.tracks[0].waveformId===queued.tracks[0].waveformId,'Global queued Redo exact stored identity');
            await click('#native-stop-all');await state('stopped');
        }

        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);console.log('PASS: original local/global Undo/Redo pointers while stopping, length/waveform/history/clock/deadline and natural STOP PCM at '+process.argv[2]);ws.close();return;
    }

    if(process.argv.includes('--stopping-norm-only')){
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'Stopping NORM audible master');
        await mode('off');await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        await click('#native-stop-all');await state('stopped');
        await evaluate(`(()=>{const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()==='NORM');e.id='stopping-norm-test';})()`);
        const rendered=async(selector,text)=>{let ready=false;for(let n=0;n<180;++n){ready=await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});return e&&!e.disabled&&(${JSON.stringify(text)}===null||e.textContent===${JSON.stringify(text)});})()`);if(ready)return;await delay(40);}assert.fail('Control not rendered/enabled: '+selector);};
        for(const reverse of [false,true]){
            await mode('off');if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await rendered('#loop-action-0','PLAY');await click('#loop-action-0');await state('playing');
            await parameter('#numBars',64);await parameter('#timeSigNum',1);await parameter('#bpmInput',120);await mode('static');
            await rendered('#loop-action-0','STOP');await click('#loop-action-0');const before=await state('stopping');assert(before.tracks[0].scheduledFrame>before.frame);
            for(let n=0;n<2;++n){
                await rendered('#stopping-norm-test',null);await exactlyOne(()=>click('#stopping-norm-test'),'Trusted stopping NORM pointer');
                const after=await wait(s=>s.tracks[0].state==='stopping'&&s.tracks[0].waveformId!==before.tracks[0].waveformId,'NORM returns to original scheduled STOP');
                for(const key of ['length','scheduledFrame','undoCount','redoCount','reverse'])assert.equal(after.tracks[0][key],before.tracks[0][key],'Stopping NORM preserves '+key);
                await wait(s=>s.outputPeak>.02,'Stopping NORM keeps actual playback audible');
            }
            await click('#native-stop-all');await state('stopped');
            // Independently exercise the real audio STOP deadline after a GUI edit.
            await mode('off');await parameter('#numBars',1);await parameter('#bpmInput',30);
            await rendered('#loop-action-0','PLAY');await click('#loop-action-0');await state('playing');await mode('static');
            await wait(s=>s.gridPosition>.05&&s.gridPosition<.15,'Early two-second STOP grid',12000);
            await rendered('#loop-action-0','STOP');await click('#loop-action-0');const deadline=await state('stopping');
            await rendered('#stopping-norm-test',null);await exactlyOne(()=>click('#stopping-norm-test'),'NORM before natural STOP');
            const committed=await wait(s=>s.tracks[0].waveformId!==deadline.tracks[0].waveformId,'Stopping NORM committed before/at STOP');
            const stopped=await state('stopped');assert.equal(stopped.tracks[0].waveformId,committed.tracks[0].waveformId);assert.equal(stopped.tracks[0].scheduledFrame,0);
            await wait(s=>s.outputPeak===0&&s.frame>=deadline.tracks[0].scheduledFrame,'Original scheduled STOP silences actual PCM');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: original NORM trusted pointers during forward/reversed scheduled STOP, repeated no-history edits, retained deadline/PCM and natural stop at '+process.argv[2]);ws.close();return;
    }

    if(process.argv.includes('--queued-norm-only')){
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'Queued NORM audible master');
        await mode('off');await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        await click('#native-stop-all');await state('stopped');
        await parameter('#bpmInput',60);await parameter('#numBars',1);await parameter('#timeSigNum',4);await mode('static');
        for(const beforeBirth of [true,false])for(const reverse of [false,true]){
            const isReverse=await evaluate(`document.getElementById('loop-0-reverse').checked`);
            if(isReverse!==reverse)await click('#loop-0-reverse');
            await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Early NORM grid phase',12000);
            await click('#loop-action-0');await state('queued');
            if(!beforeBirth)require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'early-source-start'),'1');
            const before=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady===!beforeBirth,'NORM source readiness');
            await evaluate(`(()=>{const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()==='NORM');e.id='queued-norm-test';})()`);
            await exactlyOne(()=>click('#queued-norm-test'),'Trusted queued NORM pointer');
            const after=await wait(s=>s.tracks[0].waveformId!==before.tracks[0].waveformId&&s.tracks[0].state==='queued','NORM returns to original queue');
            assert.equal(after.tracks[0].queuedSourceReady,!beforeBirth);assert.equal(after.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert.equal(after.outputPeak,0);assert.equal(after.tracks[0].length,before.tracks[0].length);
            await state('playing');await wait(s=>s.outputPeak>.02,'NORM source audible at retained grid');await click('#native-stop-all');await state('stopped');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: actual WebView trusted NORM pointer before/after forward/reversed queued graph birth, native acknowledgement, new waveform, unchanged grid/length, pre-grid silence and audible playback at '+process.argv[2]);
        ws.close();return;
    }

    if(process.argv.includes('--finalizing-controls-only')){
        const fs=require('node:fs'),path=require('node:path');
        // Audio pauses first; the message timer acknowledges it in a later turn.
        // A finalizing telemetry reply can legitimately precede that file.
        const pausedAudio=async()=>{for(let n=0;n<200&&!fs.existsSync(path.join(pcmDirectory,'audio-paused'));++n)await delay(10);
            assert(fs.existsSync(path.join(pcmDirectory,'audio-paused')),'Audio owner acknowledges pause between real callbacks');};
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'Finalization controls audible master');await mode('off');
        await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        // Original MULT creates local history only. A real overdub supplies
        // the global Undo/Redo receipt used later; never invent one for MULT.
        const toggleOD=async()=>{await evaluate(`document.activeElement.blur()`);await call('Input.dispatchKeyEvent',{type:'keyDown',key:'+',code:'NumpadAdd',windowsVirtualKeyCode:107});await call('Input.dispatchKeyEvent',{type:'keyUp',key:'+',code:'NumpadAdd',windowsVirtualKeyCode:107});};
        await toggleOD();await click('#loop-action-0');await state('overdubbing');await delay(80);await click('#loop-action-0');await state('playing');await toggleOD();
        await wait(s=>s.nextUndo===0,'Actual overdub owns global history');
        await click('#native-stop-all');await state('stopped');
        fs.writeFileSync(path.join(pcmDirectory,'input-channels'),'0');await wait(s=>!s.inputAvailable,'Finalization controls no-input bus');
        await parameter('#bpmInput',60);await parameter('#numBars',1);await parameter('#timeSigNum',4);await mode('static');
        await evaluate(`for(const [label,id] of [['MULT','wait-mult'],['Q','wait-Q'],['>','wait-nudge']]){const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===label);e.id=id;}
          window.waitActions=[];window.savedWaitEmit=__JUCE__.backend.emitEvent;__JUCE__.backend.emitEvent=function(event,payload){const request=payload?.params?.[0];if(event==='__juce__invoke'&&payload.name==='aionRequest'){if(request?.operation==='loop')waitActions.push(request.action);if(request?.operation==='setParameter'&&request.id==='syncBpm')window.waitTempoRequestId=payload.resultId;}return savedWaitEmit.apply(this,arguments);};__JUCE__.backend.addEventListener('__juce__complete',message=>{if(message.promiseId===window.waitTempoRequestId)window.waitTempoAck=message.result;});`);
        for(const [button,action] of [['#wait-Q','quantizeStart'],['#wait-nudge','nudgeStart']]){
            await evaluate(`document.getElementById('loop-start-slider-0').focus()`);
            for(const [key,code] of [['End','End'],['ArrowLeft','ArrowLeft']]){await call('Input.dispatchKeyEvent',{type:'keyDown',key,code});await call('Input.dispatchKeyEvent',{type:'keyUp',key,code});}
            await wait(s=>Math.abs(s.tracks[0].startDelay-.999)<1e-12,'Trusted range keys set Start');
            await evaluate(`document.activeElement.blur()`);await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Finalization controls early grid',12000);
            await click('#loop-action-0');await state('queued');fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');
            const before=await wait(s=>s.tracks[0].queuedSourceReady,'Finalization controls constructed source');
            fs.writeFileSync(path.join(pcmDirectory,'pause-after-finalizing'),'1');
            for(let n=0;n<100&&fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing'));++n)await delay(10);
            assert(!fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing')),'Owned host arms pause before MULT');
            await click('#wait-mult');const held=await wait(s=>s.tracks[0].state==='finalizing','Actual MULT worker result remains unaccepted');
            await pausedAudio();
            const count=await evaluate(`waitActions.filter(a=>a===${JSON.stringify(action)}).length`);await click(button);await delay(60);
            assert.equal(await evaluate(`waitActions.filter(a=>a===${JSON.stringify(action)}).length`),count,'Source action stays in real frontend FIFO while finalizing');
            assert.equal((await snapshot()).frame,held.frame,'No audio advancement during owned pause');
            fs.writeFileSync(path.join(pcmDirectory,'resume-audio'),'1');
            const length=before.tracks[0].length*2,expected=action==='quantizeStart'?1:(.999+.0625/(length/48000))-1;
            const after=await wait(s=>s.tracks[0].length===length&&Math.abs(s.tracks[0].startDelay-expected)<1e-12,'Deferred original source action applies after commit');
            assert(!after.rejected);assert.equal(await evaluate(`waitActions.filter(a=>a===${JSON.stringify(action)}).length`),count+1,'One admitted gesture after finalization');
            await wait(s=>s.frame>=before.tracks[0].scheduledFrame&&s.outputPeak>.02,'Edited doubled source audible at original grid');
            await click('#native-stop-all');await state('stopped');
        }
        // Queue trusted clicks before the first job is admitted. The original
        // controls are enabled at click time, then the actual worker is held.
        await mode('off');
        await evaluate(`for(const label of ['UNDO','REDO','NORM']){const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===label);e.id='wait-'+label;}`);
        for(const [first,button,action,factor] of [
          ['multiply','#btnGlobalUndo','undoGlobal',1],['normalize','#btnGlobalRedo','redoGlobal',2],
          ['multiply','#wait-UNDO','undo',1],['normalize','#wait-REDO','redo',2],
          ['multiply','#wait-mult','multiply',4]]){
            const before=await snapshot();
            const count=await evaluate(`waitActions.filter(a=>a===${JSON.stringify(action)}).length`);
            fs.writeFileSync(path.join(pcmDirectory,'pause-after-finalizing'),'1');
            for(let n=0;n<100&&fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing'));++n)await delay(10);
            assert(!fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing')),'Arm real finalizing pause before queued pointers');
            await pauseDispatch();await click(first==='multiply'?'#wait-mult':'#wait-NORM');await click(button);
            await evaluate(`(()=>{const queue=window.pausedHoldQueue,pump=window.savedHoldPump;AionCommandQueue.prototype.pump=pump;delete window.pauseHoldQueue;delete window.pausedHoldQueue;delete window.savedHoldPump;void pump.call(queue);})()`);
            const held=await wait(s=>s.tracks[0].state==='finalizing','First real queued edit owns worker');await pausedAudio();await delay(60);
            assert.equal(await evaluate(`waitActions.filter(a=>a===${JSON.stringify(action)}).length`),count+(first===action?1:0),'Second accepted gesture remains unsubmitted during finalization');
            assert.equal((await snapshot()).frame,held.frame,'Real audio clock remains held between callbacks');
            fs.writeFileSync(path.join(pcmDirectory,'resume-audio'),'1');
            const after=await wait(s=>s.tracks[0].state==='stopped'&&s.tracks[0].length===before.tracks[0].length*factor,'Accepted rapid '+first+' / '+action+' completes');
            assert(!after.rejected);assert.equal(await evaluate(`waitActions.filter(a=>a===${JSON.stringify(action)}).length`),count+(first===action?2:1),'Exactly one dispatch per accepted rapid gesture');
            if(action==='undo'||action==='undoGlobal'){assert.equal(after.tracks[0].waveformId,before.tracks[0].waveformId);assert.equal(after.tracks[0].redoCount,1);}
            else assert.equal(after.tracks[0].redoCount,0);
            await click('#loop-action-0');await state('playing');await wait(s=>s.outputPeak>.02,'Rapid edit result remains audible');await click('#native-stop-all');await state('stopped');
        }
        // Fresh short take keeps this parameter-ordering fixture independent
        // of the preceding large history chain. All capture and PCM are real.
        await click('#loop-0 .loop-track-delete');await state('empty');
        fs.writeFileSync(path.join(pcmDirectory,'input-channels'),'2');await wait(s=>s.inputAvailable,'Tempo fixture input');
        await click('#loop-action-0');await state('recording');await delay(120);await click('#loop-action-0');await state('playing');await click('#native-stop-all');await state('stopped');
        fs.writeFileSync(path.join(pcmDirectory,'input-channels'),'0');await wait(s=>!s.inputAvailable,'Tempo fixture no-input doubling');
        await mode('static');
        for(const bpm of [93.75,211.7]){
            await parameter('#bpmInput',137.3);await wait(s=>Math.abs(s.syncBpm-137.3)<1e-4&&s.gridPosition>.02&&s.gridPosition<.1,'Tempo fixture original grid',12000);
            await click('#loop-action-0');await state('queued');fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');
            const before=await wait(s=>s.tracks[0].queuedSourceReady,'Tempo fixture original source');
            fs.writeFileSync(path.join(pcmDirectory,'pause-after-finalizing'),'1');
            for(let n=0;n<100&&fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing'));++n)await delay(10);
            assert(!fs.existsSync(path.join(pcmDirectory,'pause-after-finalizing')));await click('#wait-mult');
            const held=await wait(s=>s.tracks[0].state==='finalizing','Tempo fixture holds actual worker acceptance');await pausedAudio();
            await evaluate('window.waitTempoAck=null');await parameter('#bpmInput',bpm);
            for(let n=0;n<100&&!(await evaluate('window.waitTempoAck?.ok'));++n)await delay(10);
            assert.equal(await evaluate('window.waitTempoAck?.ok'),true,'Actual original BPM control receives native parameter acknowledgement');
            assert.equal((await snapshot()).frame,held.frame,'Tempo accepted before any next audio callback');
            fs.writeFileSync(path.join(pcmDirectory,'resume-audio'),'1');
            const after=await wait(s=>s.tracks[0].length===before.tracks[0].length*2&&Math.abs(s.syncBpm-bpm)<1e-4,'Worker accepts old source metadata and current tempo');
            assert(!after.rejected);assert.equal(after.tracks[0].undoCount,before.tracks[0].undoCount+1);
            if(after.frame<before.tracks[0].scheduledFrame)assert.equal(after.outputPeak,0,'Tempo cannot open the retained graph grid early');
            await wait(s=>s.frame>=before.tracks[0].scheduledFrame&&s.outputPeak>.02,'Original queued grid remains audible after worker-time BPM');
            await click('#native-stop-all');await state('stopped');
        }
        await evaluate(`__JUCE__.backend.emitEvent=window.savedWaitEmit;delete window.savedWaitEmit;`);
        fs.writeFileSync(path.join(pcmDirectory,'input-channels'),'2');await wait(s=>s.inputAvailable,'Restore input after finalization control test');
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: actual MULT finalizing job, trusted Q/nudge and range keys, rapid local/global history and MULT FIFO, acknowledged worker-time BPM controls, deferred single native dispatch, exact state/Start, grid/nonzero PCM at '+process.argv[2]);ws.close();return;
    }
    if(process.argv.includes('--postbirth-multiply-only')){
        const fs=require('node:fs'),path=require('node:path');
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'No-input MULT audible master');
        await mode('off');await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        await click('#native-stop-all');await state('stopped');
        fs.writeFileSync(path.join(pcmDirectory,'input-channels'),'0');await wait(s=>!s.inputAvailable,'Owned host disables input bus between callbacks');
        assert.equal(fs.readFileSync(path.join(pcmDirectory,'input-channels-ack'),'utf8'),'0');
        await parameter('#bpmInput',60);await parameter('#numBars',1);await parameter('#timeSigNum',4);await mode('static');
        for(const reverse of [false,true]){
            if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await evaluate(`for(const label of ['MULT','UNDO','REDO']){const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===label);e.id='postbirth-mult-'+label;}`);
            await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Early no-input MULT grid',12000);await click('#loop-action-0');await state('queued');
            fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');const before=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady,'Construct original source');
            for(const label of ['MULT','UNDO','REDO']){
                await exactlyOne(()=>click('#postbirth-mult-'+label),'Trusted constructed-source '+label+' pointer');
                const after=await wait(s=>s.tracks[0].state==='playing'&&s.tracks[0].length===before.tracks[0].length*(label==='UNDO'?1:2),'No-input MULT/history completion');
                assert.equal(after.outputPeak,0,'Original future volume gate remains closed');assert.equal(after.tracks[0].undoCount,before.tracks[0].undoCount+(label==='UNDO'?0:1));
            }
            const resumeFrame=before.tracks[0].scheduledFrame;await wait(s=>s.frame>=resumeFrame&&s.outputPeak>.02,'Doubled source audible at original grid');
            await click('#native-stop-all');await state('stopped');
        }
        fs.writeFileSync(path.join(pcmDirectory,'input-channels'),'2');await wait(s=>s.inputAvailable,'Restore synthetic input bus');
        for(const reverse of [false,true])for(const near of [false,true]){
            if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Input MULT early grid',12000);await click('#loop-action-0');await state('queued');
            fs.writeFileSync(path.join(pcmDirectory,'early-source-start'),'1');
            const before=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady&&s.inputAvailable,'Input MULT constructed source and input route');
            const grid=before.tracks[0].scheduledFrame;
            if(!near&&reverse){await exactlyOne(()=>click('#loop-0 button[title="RTRG"]'),'Early gated RTRG pointer');const gated=await state('playing');assert(gated.frame<grid&&gated.outputPeak===0,'Active RTRG retains the original future volume gate');}
            if(near)await wait(s=>s.frame>=grid-24000&&s.frame<grid-12000,'Input MULT near original grid',12000);
            await exactlyOne(()=>click('#postbirth-mult-MULT'),'Trusted queued input MULT start');const capture=await state('multiplying');
            if(capture.frame<grid)assert.equal(capture.outputPeak,0,'Input capture cannot open original volume gate');
            if(near)await wait(s=>s.frame>grid+2400&&s.tracks[0].state==='multiplying'&&s.outputPeak>.02,'Capture continues across audible grid');
            if(near)assert.equal(await evaluate(`document.getElementById('loop-action-0').textContent`),'FINISH');
            await exactlyOne(()=>click(near?'#loop-action-0':'#postbirth-mult-MULT'),'Trusted input MULT/main FINISH');
            const after=await wait(s=>s.tracks[0].length>before.tracks[0].length&&['playing','queued'].includes(s.tracks[0].state),'Input append commits');
            assert.equal(after.tracks[0].undoCount,Math.min(5,before.tracks[0].undoCount+1));assert.notEqual(after.tracks[0].waveformId,before.tracks[0].waveformId);
            if(after.frame<grid)assert.equal(after.outputPeak,0,'Committed append retains pre-grid silence');
            await exactlyOne(()=>click('#postbirth-mult-UNDO'),'Input MULT Undo pointer');await wait(s=>s.tracks[0].waveformId===before.tracks[0].waveformId&&s.tracks[0].length===before.tracks[0].length,'Input Undo restores original identity/length');
            await exactlyOne(()=>click('#postbirth-mult-REDO'),'Input MULT Redo pointer');await wait(s=>s.tracks[0].waveformId===after.tracks[0].waveformId&&s.tracks[0].length===after.tracks[0].length,'Input Redo restores appended identity/length');
            await wait(s=>s.frame>=grid&&s.outputPeak>.02,'Input MULT result audible at retained grid');await click('#native-stop-all');await state('stopped');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: actual input/no-input constructed-source MULT/UNDO/REDO pointers, capture across grid, main FINISH and append/history, original grid silence/audible PCM, reverse and controlled bus lifetime at '+process.argv[2]);ws.close();return;
    }
    if(process.argv.includes('--queued-multiply-only')){
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'MULT audible master');
        await mode('off');await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        await click('#native-stop-all');await state('stopped');await parameter('#bpmInput',60);await parameter('#numBars',1);await parameter('#timeSigNum',4);await mode('static');
        for(const reverse of [false,true]){
            if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await evaluate(`for(const label of ['MULT','UNDO','REDO']){const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===label);e.id='queued-mult-'+label;}`);
            await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Early queued MULT grid',12000);await click('#loop-action-0');await state('queued');
            const before=await wait(s=>s.tracks[0].state==='queued'&&!s.tracks[0].queuedSourceReady,'MULT before source birth');
            for(const label of ['MULT','UNDO','REDO']){
                await exactlyOne(()=>click('#queued-mult-'+label),'Trusted queued '+label+' pointer');
                const after=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].length===before.tracks[0].length*(label==='UNDO'?1:2),'Queued MULT/history completed');
                assert.equal(after.tracks[0].scheduledFrame,before.tracks[0].scheduledFrame);assert(!after.tracks[0].queuedSourceReady);assert.equal(after.outputPeak,0);
                assert.equal(after.tracks[0].undoCount,before.tracks[0].undoCount+(label==='UNDO'?0:1));assert.equal(after.tracks[0].redoCount,label==='UNDO'?1:0);
            }
            await state('playing');await wait(s=>s.outputPeak>.02,'Doubled source audible via automatic callback');await click('#native-stop-all');await state('stopped');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: actual trusted queued MULT/UNDO/REDO pointers, doubled length/history, original automatic callback/grid, forward/reverse, silence and audible playback at '+process.argv[2]);ws.close();return;
    }
    if(process.argv.includes('--queued-history-only')){
        await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>s.masterGain===1,'History audible master');
        await mode('off');await click('#loop-action-0');await state('recording');await delay(350);await click('#loop-action-0');await state('playing');
        await click('#native-stop-all');await state('stopped');
        await parameter('#bpmInput',60);await parameter('#numBars',1);await parameter('#timeSigNum',4);
        for(const beforeBirth of [true,false])for(const reverse of [false,true]){
            await mode('off');
            await evaluate(`for(const label of ['MULT','UNDO','REDO']){const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()===label);e.id='queued-history-'+label;}`);
            const base=await snapshot();await exactlyOne(()=>click('#queued-history-MULT'),'Stopped history doubling');
            await wait(s=>s.tracks[0].state==='stopped'&&s.tracks[0].length===2*base.tracks[0].length,'History doubled length');
            if(await evaluate(`document.getElementById('loop-0-reverse').checked`)!==reverse)await click('#loop-0-reverse');
            await mode('static');await wait(s=>s.gridPosition>.02&&s.gridPosition<.1,'Early history grid',12000);await click('#loop-action-0');await state('queued');
            if(!beforeBirth)require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'early-source-start'),'1');
            const before=await wait(s=>s.tracks[0].state==='queued'&&s.tracks[0].queuedSourceReady===!beforeBirth,'History source readiness');
            for(const label of ['UNDO','REDO','UNDO']){
                await exactlyOne(()=>click('#queued-history-'+label),'Trusted queued '+label+' pointer');
                const after=await snapshot();assert.equal(after.tracks[0].state,beforeBirth?'queued':'playing');
                assert.equal(after.tracks[0].scheduledFrame,beforeBirth?before.tracks[0].scheduledFrame:0);assert.equal(after.outputPeak,0);
                assert.equal(after.tracks[0].length,base.tracks[0].length*(label==='REDO'?2:1));
            }
            await state('playing');await wait(s=>s.outputPeak>.02,'Restored source audible via automatic original callback');await click('#native-stop-all');await state('stopped');
        }
        assert.deepEqual(await evaluate('window.mouseErrors'),[]);assert.deepEqual(runtimeErrors,[]);
        console.log('PASS: actual trusted queued Undo/Redo pointers before/after source construction, original grid gate, length changes, forward/reverse, silence and audible playback at '+process.argv[2]);ws.close();return;
    }
    // Real trusted wheel events, not DOM dispatchEvent: original capture guard.
    await evaluate(`window.wheelEvidence=[];window.addEventListener('wheel',e=>window.wheelEvidence?.push({id:e.target.id,shift:e.shiftKey,prevented:e.defaultPrevented,trusted:e.isTrusted,focused:document.activeElement===e.target}),{capture:true,passive:false});`);
    for(const selector of ['#native-master','#loop-vol-slider-0','#bpmInput','#loop-name-0']){
        // Track-name ID follows the original markup; obtain it semantically below.
        const actual=selector==='#loop-name-0'?'#loop-0 .track-name':selector;
        for(const shifted of [false,true]){
            const before=await snapshot();
            const rect=await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(actual)});e.scrollIntoView({block:'center',behavior:'instant'});e.focus();window.wheelEvidence=[];const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,value:e.value,id:e.id,protected:e.type==='range'||e.type==='number'};})()`);
            await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
            await call('Input.dispatchMouseEvent',{type:'mouseWheel',x:rect.x,y:rect.y,deltaX:0,deltaY:120,modifiers:shifted?8:0});
            let evidence;for(let n=0;n<100;++n){evidence=await evaluate('window.wheelEvidence');if(evidence.length)break;await delay(10);}
            assert.equal(evidence.length,1,'One real wheel event reaches window capture: '+JSON.stringify({selector:actual,shifted,rect,evidence}));
            const event=evidence[0],blocked=rect.protected&&!shifted;
            assert.equal(event.id,rect.id,'Wheel targets original control');assert(event.trusted,'Use real browser input');assert.equal(event.shift,shifted);
            assert.equal(event.prevented,blocked,'Original Shift bypass / protected target');assert.equal(event.focused,!blocked,'Only protected non-Shift wheel blurs');
            if(blocked){
                assert.equal(await evaluate(`document.querySelector(${JSON.stringify(actual)}).value`),rect.value,'Blocked wheel preserves DOM value');
                const after=await snapshot();assert.equal(after.masterGain,before.masterGain);assert.equal(after.syncBpm,before.syncBpm);assert.equal(after.tracks[0].volume,before.tracks[0].volume);assert.equal(after.lastRequestId,before.lastRequestId,'Blocked wheel issues no loop command');
            }
            // Restore any platform default Shift-wheel edit through the real controls.
            await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(actual)});if(e.value!==${JSON.stringify(rect.value)}){e.value=${JSON.stringify(rect.value)};e.dispatchEvent(new Event('input',{bubbles:true}));e.dispatchEvent(new Event('change',{bubbles:true}));}e.blur();})()`);
            await delay(50);
        }
    }
    await evaluate('window.wheelEvidence=null');
    console.log('PASS: trusted native wheel protection on MASTER, loop volume and BPM; Shift bypass/text focus; blocked values and audio controls unchanged');
    await parameter('#bpmInput',120);await parameter('#numBars',1);await parameter('#timeSigNum',4);
    await click('#countInVisual');
    await mode('off');
    // The original click bypasses MASTER, but never loop capture. No device is open.
    // Fresh sessions use the accepted MASTER default 0.5; cover it, then mute
    // MASTER through the shared native parameter path so the original click-bypass
    // output/master-meter assertions stay meaningful.
    const freshMaster=await snapshot();assert.equal(freshMaster.masterGain,0.5,'Fresh session MASTER defaults to 0.5');
    assert((await evaluate(`AionNative.request(${JSON.stringify({operation:'setParameter',id:'masterGain',value:0})})`)).ok,'Explicit MASTER 0 accepted');
    const metroBefore=await wait(s=>s.masterGain===0,'Explicit MASTER 0 verified before metronome');
    await evaluate(`document.getElementById('metronomeVol').value='0.35';document.getElementById('metronomeVol').dispatchEvent(new Event('input',{bubbles:true}));`);
    await click('#metronomeBtn');
    const metroSound=await wait(s=>s.metronomeEnabled&&Math.abs(s.metronomeVolume-0.35)<0.001&&s.outputPeak>0.005,'Native metronome audible with MASTER muted');
    assert.equal(metroSound.masterPeak,0,'Native MASTER meter excludes the monitor click');
    for(let n=0;n<25;++n){assert((await evaluate(`document.getElementById('master-ascii-vu').textContent`)).includes('-inf'),'Original MASTER display excludes the audible click');await delay(25);}

    assert.equal((await snapshot()).lastRequestId,metroBefore.lastRequestId,'Metronome is independent of loop commands');
    await click('#native-stop-all');await wait(s=>s.metronomeEnabled&&s.outputPeak>0.005,'STOP ALL preserves the original metronome');
    await evaluate(`document.activeElement?.blur()`);
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'KeyN',key:'n',windowsVirtualKeyCode:78});
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'KeyN',key:'n',windowsVirtualKeyCode:78});
    await wait(s=>!s.metronomeEnabled&&s.outputPeak===0,'N stops native metronome without a click tail');
    assert.equal((await snapshot()).lastRequestId,metroBefore.lastRequestId+1,'Only STOP ALL dispatches an audio transport command');
    await evaluate(`document.getElementById('metronomeVol').value='0.5';document.getElementById('metronomeVol').dispatchEvent(new Event('input',{bubbles:true}));`);
    // Actual original SOUND checkbox and real output, with no physical device.
    await parameter('#bpmInput',240);await mode('static');
    await click('#countInAudio');await wait(s=>s.countInAudio&&!s.countInVisual,'SOUND-only lead-in');
    for(const cancel of ['#loop-action-0','#native-stop-all']){
        const previousEpoch=readPcm().epoch;require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'pcm-reset'),'');
        await waitPcm(e=>e.epoch>previousEpoch&&!e.heard,'Reset actual output evidence');
        await evaluate(`(()=>{window.soundArmedSeen=false;window.soundArmedObserver?.disconnect();const row=document.getElementById('loop-0');window.soundArmedObserver=new MutationObserver(()=>{if(row.classList.contains('armed')&&document.getElementById('loop-action-0').textContent==='CANCEL'){window.soundArmedSeen=true;window.soundArmedObserver.disconnect();}});window.soundArmedObserver.observe(row,{attributes:true,attributeFilter:['class']});})()`);
        await click('#loop-action-0');
        // Read rendered callback samples, not an occasionally sampled telemetry
        // proxy. The old exact block-meter gate remains in CountInTests.cpp.
        const pcm=await waitPcm(e=>e.heard&&e.outputPeak>0.01&&e.frame<e.scheduledFrame,'Actual callback PCM while armed');
        assert.equal(pcm.masterPeak,0,'SOUND excluded from MASTER meter');assert.equal(pcm.countInFlash,0,'SOUND does not enable VISUAL');
        await click(cancel);await state('empty');
        assert(await evaluate('window.soundArmedSeen'),'Original CANCEL state was displayed while armed');
        const lastSound=readPcm().lastAudibleFrame;
        await delay(150);for(let n=0;n<20;++n){const stopped=await snapshot();assert.equal(stopped.outputPeak,0,'Cancel leaves no delayed SOUND');assert.equal(stopped.countInFlash,0);assert.equal(stopped.tracks[0].state,'empty');await delay(50);}
        assert.equal(readPcm().lastAudibleFrame,lastSound,'Actual PCM remains silent after cancellation');
    }
    require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'pcm-stop'),'');
    await click('#countInAudio');await wait(s=>!s.countInAudio,'SOUND disabled');
    await parameter('#bpmInput',120);await mode('off');
    // Header and button are interchangeable, including release outside the button.
    await exactlyOne(()=>click('#loop-state-text-0'),'Header starts actual recording');
    await state('recording');await delay(220);
    await exactlyOne(()=>click('#loop-action-0',{outside:true}),'Dragged release finishes once');
    let playing=await state('playing');assert(playing.tracks[0].length>4800,'Real captured PCM committed');
    await evaluate(`(()=>{const e=document.getElementById('native-master');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    await wait(s=>s.outputPeak>0.02,'Captured PCM renders through production processor');
    // Original volume units remain visible at silence and after trusted range edits.
    const volumeBefore=await snapshot();
    await evaluate(`window.volumeLabelKeys=[];window.addEventListener('keydown',e=>{if(e.target.id==='loop-vol-slider-0'&&['Home','End'].includes(e.code))window.volumeLabelKeys.push({code:e.code,trusted:e.isTrusted});});document.getElementById('loop-vol-slider-0').focus();`);
    for(const [code,vkey,volume,label] of [['Home',36,0,'-infdB'],['End',35,2,'6.0dB']]){
        await call('Input.dispatchKeyEvent',{type:'keyDown',code,key:code,windowsVirtualKeyCode:vkey,nativeVirtualKeyCode:vkey});
        await call('Input.dispatchKeyEvent',{type:'keyUp',code,key:code,windowsVirtualKeyCode:vkey,nativeVirtualKeyCode:vkey});
        const changed=await wait(s=>s.tracks[0].volume===volume&&(volume===0?s.outputPeak===0:s.outputPeak>0.02),'Trusted volume label / actual PCM '+code);
        for(const field of ['waveformId','length','undoCount','redoCount'])assert.equal(changed.tracks[0][field],volumeBefore.tracks[0][field],'Volume readout preserves '+field);
        assert.equal(await evaluate(`document.getElementById('loop-vol-display-0').textContent`),label,'Original volume readout at '+volume);
    }
    assert.deepEqual(await evaluate('window.volumeLabelKeys'),[{code:'Home',trusted:true},{code:'End',trusted:true}]);
    await evaluate(`(()=>{const e=document.getElementById('loop-vol-slider-0');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));e.blur();})()`);
    await wait(s=>s.tracks[0].volume===1&&s.outputPeak>0.02,'Volume recovery after readout test');
    assert.equal(await evaluate(`document.getElementById('loop-vol-display-0').textContent`),'0.0dB');
    console.log('PASS: trusted zero/full loop-volume readouts match original units; actual silence/nonzero recovery and clip/history retained');
    // Original double-click resets must move a focused slider as well as DSP.
    await evaluate(`window.resetSliderEvents=[];window.addEventListener('dblclick',e=>{if(e.target.id?.match(/^loop-(speed|fbk)-slider-/))window.resetSliderEvents.push({id:e.target.id,trusted:e.isTrusted,focused:document.activeElement===e.target});},true);`);
    for(const [kind,field,initial,value] of [['speed','playbackRate',0.63,1],['fbk','feedback',0.23,0.8]]){
        const selector=`#loop-${kind}-slider-0`;
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.focus();e.value=${initial};e.dispatchEvent(new Event('input',{bubbles:true}));})()`);
        await wait(s=>Math.abs(s.tracks[0][field]-initial)<1e-6,'Set pre-reset '+kind);
        const before=await snapshot();
        const rect=await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`);
        for(const clickCount of [1,2]){
            await call('Input.dispatchMouseEvent',{type:'mousePressed',...rect,button:'left',clickCount});
            await call('Input.dispatchMouseEvent',{type:'mouseReleased',...rect,button:'left',clickCount});
        }
        const after=await wait(s=>s.lastRequestId>before.lastRequestId&&Math.abs(s.tracks[0][field]-value)<1e-6,'Actual double-click native reset '+kind);
        assert.equal(await evaluate(`Number(document.querySelector(${JSON.stringify(selector)}).value)`),value,'Focused '+kind+' slider must visibly reset like original JS');
        assert(await evaluate(`document.activeElement===document.querySelector(${JSON.stringify(selector)})`),'Reset stays focused');
        const evidence=await evaluate('window.resetSliderEvents');assert(evidence.some(e=>e.id===selector.slice(1)&&e.trusted&&e.focused),'Actual trusted focused double click');
        assert.equal(after.tracks[0].state,'playing');assert.equal(after.tracks[0].length,before.tracks[0].length);assert.equal(after.tracks[0].waveformId,before.tracks[0].waveformId);assert.equal(after.tracks[0].undoCount,before.tracks[0].undoCount);
        await wait(s=>s.outputPeak>0.02,'Captured PCM survives '+kind+' reset');
        await evaluate('document.activeElement.blur()');
    }
    console.log('PASS: trusted double-click resets focused Speed/Feedback position and native values; captured nonzero PCM and history retained');
    // Original synchronized range edits snap both DSP rate and the focused thumb.
    for(const sync of ['static','dynamic']){
        await mode(sync);
        for(const [initial,expected] of [[0.36,0.25],[0.37,0.5],[0.73,0.5],[0.74,1],[1.48,1],[1.49,2]]){
            await evaluate(`(()=>{const e=document.getElementById('loop-speed-slider-0');e.scrollIntoView({block:'center',behavior:'instant'});e.focus();e.value=${initial};})()`);
            const before=await snapshot();
            await call('Input.dispatchKeyEvent',{type:'rawKeyDown',key:'ArrowRight',code:'ArrowRight',windowsVirtualKeyCode:39,nativeVirtualKeyCode:39});
            await call('Input.dispatchKeyEvent',{type:'keyUp',key:'ArrowRight',code:'ArrowRight',windowsVirtualKeyCode:39,nativeVirtualKeyCode:39});
            const after=await wait(s=>s.lastRequestId>before.lastRequestId,'Synchronized speed input acknowledged');
            assert.equal(after.tracks[0].playbackRate,expected,'Original '+sync+' speed quantization after '+initial);
            assert.equal(await evaluate(`Number(document.getElementById('loop-speed-slider-0').value)`),expected,'Focused synchronized thumb snaps');
            assert(await evaluate(`document.activeElement===document.getElementById('loop-speed-slider-0')`),'Speed edit retains focus');
            for(const field of ['state','length','waveformId','undoCount'])assert.equal(after.tracks[0][field],before.tracks[0][field],'Speed preserves '+field);
            await wait(s=>s.outputPeak>0.02,'Speed edit preserves captured audio');
        }
    }
    await mode('off');
    await evaluate(`(()=>{const e=document.getElementById('loop-speed-slider-0');e.value=1;e.dispatchEvent(new Event('input',{bubbles:true}));e.blur();})()`);
    await wait(s=>s.tracks[0].playbackRate===1,'Restore manual speed');
    console.log('PASS: original static/dynamic speed quantization with focused trusted range-key input and nonzero PCM');
    const waveform=await wait(s=>s.tracks[0].waveformId>0&&s.tracks[0].wavePeaks?.length===720,'Worker waveform reaches native editor');
    assert(waveform.tracks[0].wavePeaks.some(p=>p>0.01),'Real committed PCM yields waveform peaks');
    await delay(200);
    const canvas=await evaluate(`(()=>{const c=document.querySelector('#loop-0 canvas'),ctx=c.getContext('2d'),w=c.width,h=c.height;let shaped=0;for(const x of [Math.floor(w/4),Math.floor(w/2),Math.floor(w*3/4)]){const column=ctx.getImageData(x,0,1,h).data,mid=Math.floor(h/2)*4;if(column[mid+1]>0&&column[3]===0&&column[(h-1)*4+3]===0)shaped++;}return {shaped,w,h};})()`);
    assert(canvas.shaped>=2,'Canvas shows original centered waveform bars rather than full-height progress fill: '+JSON.stringify(canvas));
    const known=await evaluate(`AionNative.request({operation:'snapshot',knownGeneration:${waveform.generation},knownWaveforms:${JSON.stringify(waveform.tracks.map(t=>t.waveformId))}})`);
    assert(!Object.hasOwn(known.tracks[0],'wavePeaks'),'Unchanged waveform payload omitted on acknowledged polls');
    const screenshot=await call('Page.captureScreenshot',{format:'png'});require('node:fs').writeFileSync(require('node:path').resolve(__dirname,'../build/native-mouse-waveform.png'),Buffer.from(screenshot.data,'base64'));
    // Drag the original Start slider using actual pointer input, then release.
    const beforePhase=await snapshot();
    const phaseRect=await evaluate(`(()=>{const e=document.getElementById('loop-start-slider-0');e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();return {x:r.x,y:r.y+r.height/2,w:r.width};})()`);
    await call('Input.dispatchMouseEvent',{type:'mousePressed',x:phaseRect.x+phaseRect.w*0.2,y:phaseRect.y,button:'left',clickCount:1});
    await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:phaseRect.x+phaseRect.w*0.7,y:phaseRect.y,buttons:1,button:'left'});
    await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:phaseRect.x+phaseRect.w*0.7,y:phaseRect.y,button:'left',clickCount:1});
    const phased=await wait(s=>s.tracks[0].startDelay>0.5&&s.tracks[0].phaseApplyFrame===0,'Mouse Start phase applied');
    assert.equal(phased.tracks[0].state,'playing');assert.equal(phased.tracks[0].length,beforePhase.tracks[0].length);assert(!phased.rejected);
    assert.equal(await evaluate(`document.getElementById('loop-delay-display-0').textContent`),Math.floor(phased.tracks[0].startDelay*(phased.tracks[0].length/phased.sampleRate*1000))+'ms');
    await wait(s=>s.outputPeak>0.02,'Phase-shifted PCM keeps playing');
    const divisions=Math.round((phased.tracks[0].length/phased.sampleRate)/(60/phased.syncBpm/4));
    const snapped=divisions>0?Math.round(phased.tracks[0].startDelay*divisions)/divisions:phased.tracks[0].startDelay;
    await exactlyOne(()=>click('#loop-0 .btn-purple[title="Quantize Start to 16th Note"]'),'Original Q button sends exactly one command');
    const quantized=await wait(s=>Math.abs(s.tracks[0].startDelay-snapped)<1e-14&&s.tracks[0].phaseApplyFrame===0,'Mouse Q phase applied');
    assert.equal(quantized.tracks[0].length,phased.tracks[0].length);assert.equal(quantized.tracks[0].state,'playing');assert(!quantized.rejected);
    await wait(s=>s.outputPeak>0.02,'Quantized PCM keeps playing');
    for(const direction of [-1,1]){
        const before=await snapshot();let expected=before.tracks[0].startDelay+direction*((60/before.syncBpm/16)/(before.tracks[0].length/before.sampleRate));
        if(expected<0)expected+=1;if(expected>1)expected-=1;if(expected<0||expected>1)expected=((expected%1)+1)%1;
        await exactlyOne(()=>click(`#loop-0 [aria-label="Nudge loop start ${direction<0?'left':'right'}"]`),'Original nudge sends one command');
        const nudged=await wait(s=>Math.abs(s.tracks[0].startDelay-expected)<1e-14&&s.tracks[0].phaseApplyFrame===0,'Mouse nudge applied');
        assert.equal(nudged.tracks[0].state,'playing');assert.equal(nudged.tracks[0].length,before.tracks[0].length);assert(!nudged.rejected);
        await wait(s=>s.outputPeak>0.02,'Nudged PCM keeps playing');
    }
    await exactlyOne(()=>click('#loop-0 button[title="RTRG"]'),'Original RTRG sends exactly one command');
    await wait(s=>s.tracks[0].startDelay===0&&s.tracks[0].phaseApplyFrame===0&&s.tracks[0].state==='playing','RTRG resets Start and replaces source');
    await wait(s=>s.outputPeak>0.02,'Retriggered PCM keeps playing');
    assert.equal(await evaluate(`document.getElementById('loop-delay-display-0').textContent`),'0ms');
    await click('#native-stop-all');await state('stopped');
    await exactlyOne(()=>click('#loop-0 button[title="RTRG"]'),'Stopped RTRG starts playback');
    await state('playing');await wait(s=>s.outputPeak>0.02,'Stopped RTRG produces PCM');

    // Real OS-repeat keydowns must reach the original global RTRG fallback.
    await evaluate(`window.retriggerKeys=[];window.addEventListener('keydown',e=>{if(e.key==='/'||e.code==='NumpadDivide')window.retriggerKeys.push({code:e.code,repeat:e.repeat,trusted:e.isTrusted,prevented:e.defaultPrevented});});`);
    for(const [code,vkey,location] of [['Slash',191,0],['NumpadDivide',111,3]]){
        const fields={code,key:'/',windowsVirtualKeyCode:vkey,nativeVirtualKeyCode:vkey,location};
        for(const repeat of [false,true,true]){
            // Move Start using genuine range-key events before each repeat, so
            // a dropped RTRG cannot pass by merely observing an already-zero value.
            await evaluate(`document.getElementById('loop-start-slider-0').focus()`);
            await call('Input.dispatchKeyEvent',{type:'keyDown',code:'ArrowRight',key:'ArrowRight',windowsVirtualKeyCode:39,nativeVirtualKeyCode:39});
            await call('Input.dispatchKeyEvent',{type:'keyUp',code:'ArrowRight',key:'ArrowRight',windowsVirtualKeyCode:39,nativeVirtualKeyCode:39});
            const before=await wait(s=>s.tracks[0].startDelay>0&&s.tracks[0].phaseApplyFrame===0,'Nonzero Start before trusted RTRG repeat');
            await exactlyOne(()=>call('Input.dispatchKeyEvent',{type:'keyDown',...fields,autoRepeat:repeat}),`Trusted ${code} repeat=${repeat} sends one RTRG`);
            const after=await wait(s=>s.tracks[0].startDelay===0&&s.tracks[0].phaseApplyFrame===0&&s.tracks[0].state==='playing'&&s.outputPeak>0.02,'RTRG repeat resets Start and renders actual PCM');
            for(const property of ['waveformId','length','undoCount','redoCount'])assert.equal(after.tracks[0][property],before.tracks[0][property],'RTRG repeat preserves '+property);
        }
        await call('Input.dispatchKeyEvent',{type:'keyUp',...fields});
        await click('#native-stop-all');const stopped=await state('stopped');
        await exactlyOne(()=>call('Input.dispatchKeyEvent',{type:'keyDown',...fields,autoRepeat:true}),'Repeated RTRG starts a stopped loop');
        await call('Input.dispatchKeyEvent',{type:'keyUp',...fields});
        const playing=await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>0.02,'Stopped repeated RTRG renders PCM');
        for(const property of ['waveformId','length','undoCount','redoCount'])assert.equal(playing.tracks[0][property],stopped.tracks[0][property]);
    }
    const retriggerKeys=await evaluate('window.retriggerKeys');assert.equal(retriggerKeys.length,8);assert(retriggerKeys.every(e=>e.trusted&&e.prevented));assert.equal(retriggerKeys.filter(e=>e.repeat).length,6,'Actual browser repeat evidence, not synthetic DOM events');
    console.log('PASS: trusted Slash/keypad Divide repeats reset nonzero Start, retrigger playing/stopped PCM exactly once, and preserve immutable clip/history at '+process.argv[2]);

    // The original Multiply shortcut finishes live append on repeat, and
    // doubles a stopped loop. Save real immutable PCM through the public API.
    const multiplyFs=require('node:fs'),multiplyPath=require('node:path');
    const saveMultiply=async label=>{
        const s=await snapshot(),filename=`KeyboardMult_${process.argv[2]}_${label}_${Date.now()}.wav`;
        const reply=await evaluate(`AionNative.request(${JSON.stringify({operation:'exportLoop',track:0,generation:s.generation,waveformId:s.tracks[0].waveformId,filename})})`);assert(reply.ok);
        await wait(s=>s.exportStatus==='Choose a WAV destination','Multiply PCM picker ready');
        multiplyFs.writeFileSync(multiplyPath.join(pcmDirectory,filename+'.choose'),'');
        const done=await wait(s=>!s.exportBusy,'Multiply PCM exported');assert.equal(done.exportStatus,'WAV saved');
        const bytes=multiplyFs.readFileSync(multiplyPath.join(pcmDirectory,filename));assert.equal(bytes.length,44+s.tracks[0].length*4);assert.equal(bytes.readUInt16LE(22),2);assert.equal(bytes.readUInt32LE(24),48000);assert.equal(bytes.readUInt16LE(34),16);return bytes;
    };
    const multiplyBase=await snapshot(),multiplyBasePcm=await saveMultiply('Base');
    assert(multiplyBasePcm.subarray(44).some(v=>v),'Multiply base contains actual nonzero stereo PCM');
    await evaluate(`window.multiplyKeys=[];window.addEventListener('keydown',e=>{if(e.key==='\\\\')window.multiplyKeys.push({repeat:e.repeat,trusted:e.isTrusted,prevented:e.defaultPrevented});});document.querySelector('#loop-0 button[title="RTRG"]').focus();`);
    const multiplyFields={code:'Backslash',key:'\\',windowsVirtualKeyCode:220,nativeVirtualKeyCode:220};
    await exactlyOne(()=>call('Input.dispatchKeyEvent',{type:'keyDown',...multiplyFields}),'Backslash begins interactive Multiply');await state('multiplying');
    await delay(180);
    await exactlyOne(()=>call('Input.dispatchKeyEvent',{type:'keyDown',...multiplyFields,autoRepeat:true}),'Repeated Backslash finishes interactive Multiply');
    const multiplied=await wait(s=>s.tracks[0].state==='playing'&&s.tracks[0].length>multiplyBase.tracks[0].length&&s.outputPeak>0.02,'Repeated Multiply commits appended stereo PCM');
    assert.notEqual(multiplied.tracks[0].waveformId,multiplyBase.tracks[0].waveformId);assert.equal(multiplied.tracks[0].undoCount,multiplyBase.tracks[0].undoCount+1);
    const multipliedPcm=await saveMultiply('Append');assert.deepEqual(multipliedPcm.subarray(44,44+multiplyBase.tracks[0].length*4),multiplyBasePcm.subarray(44),'Interactive Multiply keeps the original PCM prefix byte-for-byte');assert(multipliedPcm.subarray(44+multiplyBase.tracks[0].length*4).some(v=>v),'Appended native input is nonzero PCM');
    await exactlyOne(()=>click('#loop-0 button[title="UNDO"]'),'Undo keyboard append');await wait(s=>s.tracks[0].waveformId===multiplyBase.tracks[0].waveformId&&s.tracks[0].length===multiplyBase.tracks[0].length,'Undo restores Multiply base');assert.deepEqual(await saveMultiply('Undo'),multiplyBasePcm);
    await exactlyOne(()=>click('#loop-0 button[title="REDO"]'),'Redo keyboard append');await wait(s=>s.tracks[0].waveformId===multiplied.tracks[0].waveformId,'Redo restores keyboard append');assert.deepEqual(await saveMultiply('Redo'),multipliedPcm);
    await exactlyOne(()=>click('#loop-0 button[title="UNDO"]'),'Restore base before stopped Multiply');await wait(s=>s.tracks[0].waveformId===multiplyBase.tracks[0].waveformId,'Base restored');
    await click('#native-stop-all');await state('stopped');
    await exactlyOne(()=>call('Input.dispatchKeyEvent',{type:'keyDown',...multiplyFields,autoRepeat:true}),'Held Backslash repeat doubles stopped PCM');await call('Input.dispatchKeyEvent',{type:'keyUp',...multiplyFields});
    await wait(s=>s.tracks[0].state==='stopped'&&s.tracks[0].length===multiplyBase.tracks[0].length*2,'Stopped repeated Multiply doubles the buffer');
    const doubledPcm=await saveMultiply('Double');assert.deepEqual(doubledPcm.subarray(44),Buffer.concat([multiplyBasePcm.subarray(44),multiplyBasePcm.subarray(44)]),'Stopped Multiply stores two exact original PCM copies');
    await exactlyOne(()=>click('#loop-0 button[title="UNDO"]'),'Undo repeated stopped Multiply');await wait(s=>s.tracks[0].waveformId===multiplyBase.tracks[0].waveformId&&s.tracks[0].length===multiplyBase.tracks[0].length,'Stopped Multiply undo restores base');assert.deepEqual(await saveMultiply('DoubleUndo'),multiplyBasePcm);
    await exactlyOne(()=>click('#loop-0 button[title="RTRG"]'),'Restore playback after Multiply regression');await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>0.02,'Original PCM plays after keyboard Multiply undo');
    const multiplyKeys=await evaluate('window.multiplyKeys');assert.equal(multiplyKeys.length,3);assert(multiplyKeys.every(e=>e.trusted&&e.prevented));assert.deepEqual(multiplyKeys.map(e=>e.repeat),[false,true,true]);
    console.log('PASS: trusted Backslash repeats finish real Multiply append and double stopped PCM, exact stereo WAV prefix/copies, Undo/Redo and restored nonzero playback at '+process.argv[2]);

    // Original STUT is momentary: actual pointer hold, release outside and blur.
    const stutRect=()=>evaluate(`(()=>{const e=[...document.querySelectorAll('#loop-0 button')].find(e=>e.textContent.trim()==='STUT');e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:e.disabled};})()`);
    const stutDown=async()=>{const r=await stutRect();assert(!r.disabled);await call('Input.dispatchMouseEvent',{type:'mousePressed',x:r.x,y:r.y,button:'left',clickCount:1});};
    await evaluate(`window.stutDraws=[];window.originalStutDraw=AionDrawWaveform;window.AionDrawWaveform=(...args)=>{if(args[0].id==='loop-wave-0')window.stutDraws.push(args[2]);return window.originalStutDraw(...args);};`);
    const beforeStut=await snapshot();await stutDown();
    const fragment=await wait(s=>s.tracks[0].stuttering&&s.outputPeak>0.02,'Held STUT repeats native PCM');
    assert.equal(fragment.tracks[0].state,'playing');assert.equal(fragment.tracks[0].length,beforeStut.tracks[0].length);assert(fragment.tracks[0].stutterEnd>fragment.tracks[0].stutterStart);
    assert(fragment.tracks[0].stutterClock,'Original visual clock enabled');await delay(300);await evaluate('window.stutDraws=[]');await delay(600);
    const drawn=await evaluate('window.stutDraws'),from=fragment.tracks[0].stutterStart/fragment.tracks[0].length,to=fragment.tracks[0].stutterEnd/fragment.tracks[0].length;
    assert(drawn.some(p=>p<from-0.02||p>to+0.02),'Original playhead continues outside the repeated fragment: '+JSON.stringify({drawn,from,to}));
    await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:1190,y:790,button:'left',buttons:1});await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:1190,y:790,button:'left',clickCount:1});
    await wait(s=>!s.tracks[0].stuttering&&s.tracks[0].stutterClock&&s.tracks[0].state==='playing'&&s.outputPeak>0.02,'Release outside STUT resumes full PCM');
    await stutDown();await wait(s=>s.tracks[0].stuttering,'STUT before blur');await evaluate(`window.dispatchEvent(new Event('blur'))`);await wait(s=>!s.tracks[0].stuttering,'Blur releases STUT');
    await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:1190,y:790,button:'left',clickCount:1});
    // Suppress unload/blur release RPCs, and navigate to a page with no bootstrap.
    // The native editor must release the held fragment without any JS cleanup.
    await evaluate(`(()=>{const backend=window.__JUCE__.backend,emit=backend.emitEvent;backend.emitEvent=function(type,data){if(data.params?.[0]?.operation==='releaseStutter')return;return emit.call(this,type,data);};})()`);
    require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'navigation-probe-start'),'1');
    await stutDown();await wait(s=>s.tracks[0].stuttering,'STUT before navigation with lost unload RPC');
    const heldNavigation=await waitNavigation(e=>e.stuttering&&e.playing&&e.outputPeak>0.02,'Audio-owned held fragment before blank navigation');
    assert.deepEqual(await evaluate('window.mouseErrors'),[]);await call('Page.navigate',{url:'about:blank'});
    let blank=false;for(let n=0;n<100&&!blank;++n){try{blank=await evaluate(`location.href==='about:blank'`);}catch(error){if(!/context|navigat/i.test(error.message))throw error;}if(!blank)await delay(40);}assert(blank,'Navigation reaches blank document with no Aion frontend');
    const releasedNavigation=await waitNavigation(e=>e.frame>heldNavigation.frame&&!e.stuttering&&e.playing&&e.outputPeak>0.02,'Native blank navigation releases STUT despite lost unload RPC and absent bootstrap');
    assert.equal(releasedNavigation.length,heldNavigation.length);assert.equal(releasedNavigation.waveformId,heldNavigation.waveformId,'Native navigation preserves stored PCM');
    require('node:fs').writeFileSync(require('node:path').join(pcmDirectory,'navigation-probe-stop'),'1');await call('Page.navigate',{url:target.url});
    let restored=false;for(let n=0;n<100&&!restored;++n){try{restored=await evaluate(`location.href===${JSON.stringify(target.url)}&&document.readyState==='complete'&&typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`);}catch(error){if(!/context|navigat/i.test(error.message))throw error;}if(!restored)await delay(40);}assert(restored,'Original editor returns after blank-navigation regression');
    await wait(s=>!s.tracks[0].stuttering&&s.tracks[0].state==='playing','Native release remains after editor returns');
    await evaluate(`window.mouseErrors=[];window.addEventListener('error',e=>window.mouseErrors.push(e.message));document.documentElement.style.scrollBehavior='auto'`);
    await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:1190,y:790,button:'left',clickCount:1});
    await stutDown();await wait(s=>s.tracks[0].stuttering,'STUT before editor reload');assert.deepEqual(await evaluate('window.mouseErrors'),[]);await call('Page.reload');await delay(400);
    for(let n=0;n<100;++n){if(await evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`))break;await delay(100);}
    await wait(s=>!s.tracks[0].stuttering&&s.tracks[0].state==='playing','Reload releases held STUT without stopping the loop');
    await evaluate(`window.mouseErrors=[];window.addEventListener('error',e=>window.mouseErrors.push(e.message));document.documentElement.style.scrollBehavior='auto'`);
    await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:1190,y:790,button:'left',clickCount:1});
    // A held start behind a paused queue must never fire after its release.
    await pauseDispatch();await stutDown();await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:1190,y:790,button:'left',clickCount:1});await resumeDispatch();await delay(150);assert(!(await snapshot()).tracks[0].stuttering,'Released queued STUT cannot latch later');

    const namedPcm=await snapshot();
    await click('#loop-0 .track-name');await call('Input.insertText',{text:'Guitarra Á 1 + 😀'});
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Enter',key:'Enter',windowsVirtualKeyCode:13});
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Enter',key:'Enter',windowsVirtualKeyCode:13});
    const renamed=await wait(s=>s.tracks[0].name==='Guitarra Á 1 + 😀','Rename real playing PCM');
    assert.equal(renamed.lastRequestId,namedPcm.lastRequestId,'Name input cannot trigger loop keyboard shortcuts');
    assert.equal(renamed.tracks[0].length,namedPcm.tracks[0].length);assert.equal(renamed.tracks[0].state,'playing');
    await wait(s=>s.outputPeak>0.02,'Renamed PCM keeps playing');

    // Pause only frontend dispatch, preserving real core PCM and audio callbacks.
    // A deletion queued at 4s must be discarded if focus is then lost.
    const beforeBlur=await snapshot();
    await pauseDispatch();
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Digit1',key:'1',windowsVirtualKeyCode:49});await delay(4200);
    await evaluate(`window.dispatchEvent(new Event('blur'))`);
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Digit1',key:'1',windowsVirtualKeyCode:49});
    await resumeDispatch();
    // The short STOP has expired after the queue's existing 3s limit. Retain
    // this case: the uncancelled deletion used to erase the still-playing clip.
    const afterBlur=await state('playing');assert.equal(afterBlur.tracks[0].length,beforeBlur.tracks[0].length,'Blur invalidates queued deletion, preserving actual PCM');
    await delay(200);assert.equal((await snapshot()).lastRequestId,beforeBlur.lastRequestId,'Expired short STOP and cancelled hold send no commands');
    await wait(s=>s.outputPeak>0.02,'PCM retained after cancelling queued deletion');
    // Also cover an acknowledged STOP: only hold commands wait behind dispatch.
    const beforeAckBlur=await snapshot();
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Digit1',key:'1',windowsVirtualKeyCode:49});await state('stopped');
    await pauseDispatch();await delay(4200);await evaluate(`window.dispatchEvent(new Event('blur'))`);
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Digit1',key:'1',windowsVirtualKeyCode:49});await resumeDispatch();
    const acknowledged=await state('stopped');assert.equal(acknowledged.tracks[0].length,beforeAckBlur.tracks[0].length,'Cancelled queued delete preserves an already-stopped clip');
    assert.equal(acknowledged.lastRequestId,beforeAckBlur.lastRequestId+1,'Acknowledged short STOP remains the only command');
    await click('#loop-action-0');await state('playing');await wait(s=>s.outputPeak>0.02,'Stopped PCM still replays after cancellation');
    // Clear/re-record while the physical key remains held: an old STOP cannot
    // delete the replacement take when its original 4s deadline arrives.
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Digit1',key:'1',windowsVirtualKeyCode:49});await state('stopped');
    await click('#loop-0 .loop-track-delete');await state('empty');
    assert.equal((await snapshot()).tracks[0].name,'','DEL clears the name with the real loop');
    await click('#loop-action-0');await state('recording');await delay(180);await click('#loop-action-0');
    const replacement=await state('playing');await delay(4200);
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Digit1',key:'1',windowsVirtualKeyCode:49});
    const protectedTake=await state('playing');assert.equal(protectedTake.tracks[0].length,replacement.tracks[0].length,'DEL cancels stale holds before a replacement take');
    await wait(s=>s.outputPeak>0.02,'Replacement PCM survives the previous gesture deadline');
    // Seed a finalization wait in the actual frontend FIFO, without changing
    // snapshots or PCM. DEL must cancel unsent actions and clear immediately.
    await evaluate(`window.savedClearPump=AionCommandQueue.prototype.pump;AionCommandQueue.prototype.pump=function(){window.clearTestQueue=this;return window.savedClearPump.call(this);};`);
    for(let n=0;n<60;++n){if(await evaluate(`!!window.clearTestQueue`))break;await delay(25);}
    await evaluate(`AionCommandQueue.prototype.pump=window.savedClearPump;window.clearTestQueue.enqueue(()=>AionCommandQueue.wait,{track:0});window.clearTestQueue.enqueue(()=>({action:'record',track:0,value:0}),{track:0});delete window.savedClearPump;delete window.clearTestQueue;`);
    const beforeDeferredClear=await snapshot();await click('#loop-0 .loop-track-delete');
    const immediatelyCleared=await wait(s=>s.tracks[0].state==='empty','DEL bypasses finalization wait',1200);
    assert.equal(immediatelyCleared.lastRequestId,beforeDeferredClear.lastRequestId+1,'Only explicit DEL dispatches');
    await delay(3200);assert.equal((await snapshot()).tracks[0].state,'empty','Cancelled deferred record cannot resurrect the deleted loop');
    await click('#loop-action-0');await state('recording');await delay(180);await click('#loop-action-0');await state('playing');
    // The 4s STOP gesture must clear just like DEL, even behind another track's
    // finalization wait, and discard an unsent record belonging to this track.
    // Native PCM can auto-play before this document receives its next snapshot.
    // Press the actual visible STOP, never a stale FINISH/RECORD origin (which
    // correctly cannot delete). Keep the original post-press timing/assertions.
    let stopRendered=false;for(let n=0;n<180;++n){stopRendered=await evaluate(`document.querySelector('#loop-action-0')?.textContent.trim()==='STOP'`);if(stopRendered)break;await delay(40);}assert(stopRendered,'Deferred hold starts on visible STOP');
    await evaluate(`window.deferredHoldTrace=[];window.deferredHoldListener=e=>{if(!e.code||e.code==='Digit1')window.deferredHoldTrace.push({type:e.type,key:e.code,target:e.target===window?'window':e.target?.id,time:performance.now(),focus:document.hasFocus()});};for(const type of ['blur','focus','pagehide','keydown','keyup'])window.addEventListener(type,window.deferredHoldListener,true);`);
    await evaluate(`window.savedOriginPress=AionPerformance.prototype.press;AionPerformance.prototype.press=function(id,key){const state=this.actions.track(id)?.state,result=window.savedOriginPress.call(this,id,key),p=this.presses.get(key);window.deferredHoldTrace.push({type:'origin',state,initial:p?.initialState,canDelete:p?.canDelete,button:document.querySelector('#loop-action-0')?.textContent,time:performance.now()});return result;};`);
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Digit1',key:'1',windowsVirtualKeyCode:49});await state('stopped');
    assert(await evaluate(`window.deferredHoldTrace.some(e=>e.type==='origin'&&e.initial==='playing'&&e.canDelete===true)`),'Deferred deletion must own a real STOP-origin press');
    await pauseDispatch();await delay(2800);
    await evaluate(`window.pausedHoldQueue.enqueue(()=>AionCommandQueue.wait,{track:1});window.pausedHoldQueue.enqueue(()=>({action:'record',track:0,value:0}),{track:0});`);
    await resumeDispatch();await delay(1400);
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Digit1',key:'1',windowsVirtualKeyCode:49});
    try{await wait(s=>s.tracks[0].state==='empty','Held STOP bypasses another track finalization wait',1200);}
    catch(error){console.error('Deferred hold focus/navigation evidence',await evaluate('JSON.stringify(window.deferredHoldTrace)'));throw error;}
    await evaluate(`for(const type of ['blur','focus','pagehide','keydown','keyup'])window.removeEventListener(type,window.deferredHoldListener,true);delete window.deferredHoldListener;delete window.deferredHoldTrace;`);
    await evaluate(`AionPerformance.prototype.press=window.savedOriginPress;delete window.savedOriginPress;`);
    await delay(3200);assert.equal((await snapshot()).tracks[0].state,'empty','Held STOP discards a queued replacement recording');
    await click('#loop-action-0');await state('recording');await delay(180);await click('#loop-action-0');await state('playing');
    const beforeHold=await snapshot();
    await click('#loop-action-0',{hold:3800});
    const kept=await state('stopped');assert.equal(kept.tracks[0].length,beforeHold.tracks[0].length,'Releasing STOP before 4s keeps PCM');
    await delay(400);assert.equal((await snapshot()).tracks[0].length,kept.tracks[0].length,'Released hold cannot delete later');
    await click('#loop-action-0');await state('playing');
    await click('#loop-action-0',{hold:4200});
    const heldStop=await state('empty');
    assert.equal(heldStop.tracks[0].length,0,'Holding STOP intentionally deletes a bad loop');
    assert.equal(heldStop.tracks[0].undoCount,0,'Quick delete clears local undo history');
    await click('#loop-action-0');await state('recording');await delay(220);
    await click('#loop-action-0');await state('playing');
    await exactlyOne(()=>click('#loop-state-symbol-0'),'Header stops playback');await state('stopped');
    await exactlyOne(()=>click('#loop-action-0'),'Mouse replays committed loop');await state('playing');
    // Clicking nested controls/waveform must never also toggle transport.
    const beforeWave=await snapshot();await click('#loop-wave-0');await delay(250);
    assert.equal((await snapshot()).lastRequestId,beforeWave.lastRequestId,'Waveform never toggles transport');
    const choice=await wait(s=>s.exportStatus==='Choose a WAV destination','Waveform picker ready');
    require('node:fs').writeFileSync(require('node:path').resolve(__dirname,`../build/windows/Release/wav-export-${process.argv[2]||64}`,choice.exportFilename+'.choose'),'');
    await wait(s=>!s.exportBusy,'Waveform export finishes independently');
    await exactlyOne(()=>click('#loop-0 .loop-track-controls button[aria-pressed]'),'Nested control sends only its own action');
    await exactlyOne(()=>click('#loop-0 .loop-track-controls button[aria-pressed]'),'Unmute without toggling transport');
    await exactlyOne(()=>click('#native-stop-all'),'Stop all');await state('stopped');
    await click('#loop-0 .loop-track-delete');await state('empty');
    // FINISH may commit and auto-play before 600ms; the same hold must not stop it.
    await click('#loop-action-0');await state('recording');await delay(180);
    await click('#loop-action-0',{hold:4200});playing=await state('playing');
    const finishedLength=playing.tracks[0].length;assert(finishedLength>4800,'Held FINISH commits PCM');
    await wait(s=>s.outputPeak>0.02,'Held FINISH preserves auto-play');
    await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Digit1',key:'1',windowsVirtualKeyCode:49});await delay(4200);
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Digit1',key:'1',windowsVirtualKeyCode:49});
    const heldKeyStop=await state('empty');assert.equal(heldKeyStop.tracks[0].length,0,'Held keyboard STOP also quick-deletes the bad loop');
    // STATIC: arm cancellation, automatic capture, exact length, queued play cancellation.
    await mode('static');
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early static grid phase');
    await exactlyOne(()=>click('#loop-action-0'),'Mouse arms static capture');await state('armed');
    await exactlyOne(()=>click('#loop-action-0'),'Mouse cancels arm');await state('empty');
    await exactlyOne(()=>click('#loop-state-text-0'),'Header arms static capture');
    await state('recording');playing=await state('playing');
    assert.equal(playing.tracks[0].length,96000,'Static capture has exact two-second grid PCM');
    await wait(s=>s.outputPeak>0.02,'Static PCM playback');
    // A queued stop is still playing audio; show the original pending symbol,
    // then the stopped symbol only after an immediate second STOP.
    await pendingStopDisplay();
    await earlySpeed();
    await earlyRetrigger();
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early queued-play grid phase');
    await exactlyOne(()=>click('#loop-action-0'),'Queue static play');await state('queued');
    await exactlyOne(()=>click('#loop-state-text-0'),'Header cancels queued play');await state('stopped');
    await delay(2100);assert.equal((await snapshot()).tracks[0].state,'stopped','Cancelled play stays cancelled across grid');
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early held queued-cancel phase');
    await click('#loop-action-0');await state('queued');
    await click('#loop-action-0',{hold:4200});
    const heldCancel=await state('stopped');assert.equal(heldCancel.tracks[0].length,96000,'Holding queued CANCEL preserves PCM');
    await exactlyOne(()=>click('#loop-action-0'),'Queue playback again');await state('playing');
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early double-stop grid phase');
    // Assert both acknowledgements, then check late duplicates after the pair.
    // Extra CDP/state settling between taps can otherwise cross the bar and
    // correctly turn the second tap into PLAY instead of STOP NOW.
    const queuedStop=await exactlyOne(()=>click('#loop-action-0'),'Queue quantized stop',true);assert.equal(queuedStop.tracks[0].state,'stopping');
    const cutStop=await exactlyOne(()=>click('#loop-action-0'),'Second mouse stop cuts now');await state('stopped');
    assert.equal(cutStop.lastRequestId,queuedStop.lastRequestId+1,'Exactly two commands across the quantized-stop pair');
    await click('#loop-0 .loop-track-delete');await state('empty');
    // DYNAMIC: starts on mouse down, first finish schedules, second finishes immediately.
    await mode('dynamic');
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early dynamic grid phase');
    await exactlyOne(()=>click('#loop-action-0'),'Dynamic mouse starts recording');await state('recording');
    const live=await wait(s=>s.liveInput?.track===0&&s.liveInput.samples.length===512&&s.liveInput.samples.some(v=>Math.abs(v)>0.02),'Native DYNAMIC input trace');
    assert.equal(live.liveInput.startFrame,live.tracks[0].captureStartFrame);
    await delay(200);
    const trace=await evaluate(`(()=>{const c=document.querySelector('#loop-0 canvas'),p=c.getContext('2d').getImageData(0,0,c.width,c.height).data;let red=0,yellow=0;for(let i=0;i<p.length;i+=4){if(p[i]>0&&p[i+1]===0&&p[i+2]===0)red++;if(p[i]>0&&p[i+1]>0&&p[i+2]===0)yellow++;}return {red,yellow};})()`);
    assert(trace.red>20&&trace.yellow>0,'Original red live trace and dynamic bar markers visible: '+JSON.stringify(trace));
    const liveImage=await call('Page.captureScreenshot',{format:'png'});require('node:fs').writeFileSync(require('node:path').resolve(__dirname,'../build/native-live-input.png'),Buffer.from(liveImage.data,'base64'));
    await mode('off');await delay(150);
    const off=await snapshot(),expectedProgress=Math.min(1,(off.frame-off.tracks[0].captureStartFrame)/off.sampleRate/10);
    const actualProgress=await evaluate(`(()=>{const c=document.querySelector('#loop-0 canvas'),ctx=c.getContext('2d'),p=ctx.getImageData(0,0,c.width,c.height).data;for(let x=0;x<c.width;x++)if(p[x*4]===255&&p[x*4+1]===255&&p[x*4+2]===255)return x/c.width;return -1;})()`);
    assert(Math.abs(actualProgress-expectedProgress)<0.06,'Switching sync off restores original ten-second recording playhead');
    await mode('dynamic');


    // Screenshot/mode setup can consume the remaining bar. Require a fresh
    // early phase so this case exercises queued finish, not the original 50ms
    // immediate-finish boundary. Keep stopPending mandatory below.
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early observed dynamic finish phase');
    await delay(200);await click('#loop-action-0');
    await wait(s=>s.tracks[0].stopPending,'Dynamic finish deadline');
    playing=await state('playing');assert(playing.tracks[0].length>0&&playing.tracks[0].dynamicRecorded,'Dynamic PCM committed');
    assert(!playing.liveInput,'Finished capture stops live input delivery');
    await wait(s=>s.outputPeak>0.02,'Dynamic PCM playback');
    await click('#native-stop-all');await state('stopped');
    await click('#loop-0 .loop-track-delete');await state('empty');
    await wait(s=>s.gridPosition>0.03&&s.gridPosition<0.2,'Early dynamic second-tap phase');
    await click('#loop-action-0');await state('recording');await delay(150);
    const nextLive=await wait(s=>s.liveInput?.track===0&&s.liveInput.startFrame===s.tracks[0].captureStartFrame,'New take owns its live trace');assert.notEqual(nextLive.liveInput.startFrame,live.liveInput.startFrame,'Old trace cannot bleed into a later take');
    await click('#loop-action-0');await wait(s=>s.tracks[0].stopPending,'Dynamic scheduled finish before second tap');
    await click('#loop-action-0');playing=await state('playing');
    assert(playing.tracks[0].length<96000,'Second finish mouse tap commits before the bar deadline');
    await click('#native-stop-all');await state('stopped');
    await click('#loop-0 .loop-track-delete');await state('empty');
    // A short fixed take can finish automatically while RECORD is still held.
    await parameter('#bpmInput',600);await parameter('#timeSigNum',1);
    await mode('static');await wait(s=>s.syncBpm===600&&s.syncNum===1,'Fast static grid');
    await click('#loop-action-0',{hold:4200});
    const heldRecord=await state('playing');assert.equal(heldRecord.tracks[0].length,4800,'Held RECORD does not stop an auto-completed take');
    await click('#native-stop-all');await state('stopped');
    await click('#loop-0 .loop-track-delete');await state('empty');
    await parameter('#bpmInput',120);await parameter('#timeSigNum',4);
    await mode('off');
    await click('#autoPlayAfterRecord');await wait(s=>!s.autoPlayAfterRecord,'Auto-play off');
    await click('#loop-action-0');await state('recording');await delay(150);await click('#loop-action-0');await state('stopped');
    await click('#loop-action-0');await state('playing');
    await wait(s=>s.outputPeak>0.02,'Explicit play with auto-play disabled');
    await click('#native-stop-all');await state('stopped');
    await click('#loop-0 .loop-track-delete');await state('empty');
    const rapidBefore=await snapshot();
    await click('#loop-action-0');await click('#loop-action-0');await click('#loop-action-0');
    const rapidAfter=await state('playing');
    assert.equal(rapidAfter.lastRequestId,rapidBefore.lastRequestId+3,'Rapid record/finish/play resolves against acknowledged native state');
    assert(rapidAfter.tracks[0].length>0&&!rapidAfter.rejected,'Rapid mouse sequence commits real audio');
    await delay(750);assert.equal((await snapshot()).lastRequestId,rapidAfter.lastRequestId,'Released mouse gestures leave no delayed hold');
    // Original X and DEL ALL share the real native command and confirmation.
    await click('#loop-action-19');await state('recording',19);await delay(150);await click('#loop-action-19');await state('stopped',19);
    const bankBefore=await snapshot();assert(bankBefore.tracks[0].length>0&&bankBefore.tracks[19].length>0,'Two real recorded loops before DEL ALL');
    const x=async()=>{await call('Input.dispatchKeyEvent',{type:'keyDown',code:'KeyX',key:'x',windowsVirtualKeyCode:88});await call('Input.dispatchKeyEvent',{type:'keyUp',code:'KeyX',key:'x',windowsVirtualKeyCode:88});};
    await click('#loop-0 .track-name');await x();await delay(150);assert.equal(clearDialogs.length,0,'X in a loop name cannot prompt or delete');await evaluate('document.activeElement.blur()');
    await x();assert.deepEqual(clearDialogs,['Clear ALL loops and master recordings?'],'Original confirmation text');
    await delay(150);let cancelled=await snapshot();assert.equal(cancelled.lastRequestId,bankBefore.lastRequestId,'Cancelled X emits no audio command');
    for(const id of [0,19]){assert.equal(cancelled.tracks[id].waveformId,bankBefore.tracks[id].waveformId);assert.equal(cancelled.tracks[id].length,bankBefore.tracks[id].length);assert.equal(cancelled.tracks[id].state,bankBefore.tracks[id].state);}
    await wait(s=>s.outputPeak>0.02,'Cancelled X preserves actual loop playback');
    await stutDown();await wait(s=>s.tracks[0].stuttering,'STUT held before DEL ALL');await pauseDispatch();
    for(const [code,key,vk] of [['Digit1','1',49],['Digit2','2',50]])await call('Input.dispatchKeyEvent',{type:'keyDown',code,key,windowsVirtualKeyCode:vk});
    const beforeClear=await snapshot();acceptClear=true;await x();assert.equal(clearDialogs.length,2);
    await resumeDispatch();const cleared=await wait(s=>s.tracks.every(t=>t.state==='empty'&&t.length===0&&!t.stuttering)&&s.outputPeak===0,'Confirmed X clears all real PCM and held STUT');
    assert.equal(cleared.lastRequestId,beforeClear.lastRequestId+1,'Only clearAll survives paused older play/record gestures');
    await delay(4300);assert.equal((await snapshot()).lastRequestId,cleared.lastRequestId,'Cancelled held timers cannot revive or delete after X');
    for(const [code,key,vk] of [['Digit1','1',49],['Digit2','2',50]])await call('Input.dispatchKeyEvent',{type:'keyUp',code,key,windowsVirtualKeyCode:vk});
    await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:1190,y:790,button:'left',clickCount:1});
    acceptClear=false;const beforeButton=await snapshot();await click('#mod-menu button[data-i18n="CLEAR_ALL"]');assert.equal(clearDialogs.length,3);assert.equal((await snapshot()).lastRequestId,beforeButton.lastRequestId,'Original DEL ALL button still cancels without a command');
    acceptClear=true;await exactlyOne(()=>click('#mod-menu button[data-i18n="CLEAR_ALL"]'),'Original DEL ALL button still clears through shared handler');
    assert(clearDialogs.every(message=>message==='Clear ALL loops and master recordings?'));
    console.log('PASS: original X/DEL ALL native confirmation cancel/accept, text focus, real stored PCM, held STUT and paused key/timer cancellation');
    // Real keypad input: Shift does not choose the Digit-row bank; navigation
    // cannot start/stop audio, and key-up remains physical across NumLock changes.
    await evaluate(`document.activeElement.blur();window.padEvents=[];document.addEventListener('keydown',e=>{if(e.code.startsWith('Numpad'))window.padEvents.push({code:e.code,key:e.key,shift:e.shiftKey});},true);`);
    const keypad=(type,digit,key,shift=false,virtualKey=96+Number(digit))=>call('Input.dispatchKeyEvent',{type,code:'Numpad'+digit,key,modifiers:shift?8:0,windowsVirtualKeyCode:virtualKey,isKeypad:true});
    for(const [digit,id,nav,virtualKey] of [['1',0,'End',35],['0',9,'Insert',45]]){
        await keypad('keyDown',digit,digit,true);const padRecord=await state('recording',id);assert.equal(padRecord.tracks[id+10].state,'empty','Shift+keypad keeps the original lower bank');
        await keypad('keyUp',digit,nav,false,virtualKey);await delay(180);
        await keypad('keyDown',digit,digit,true);await keypad('keyUp',digit,nav,false,virtualKey);const padTake=await state('stopped',id);assert(padTake.tracks[id].length>0,'Keypad commits actual captured audio');
        await keypad('keyDown',digit,digit,true);await keypad('keyUp',digit,nav,false,virtualKey);
        const padPlay=await wait(s=>s.tracks[id].state==='playing'&&s.outputPeak>0.02,'Keypad take produces native PCM');
        const navKeys=['Insert','End','ArrowDown','PageDown','ArrowLeft','Clear','ArrowRight','Home','ArrowUp','PageUp'],navVk=[45,35,40,34,37,12,39,36,38,33];
        for(let n=0;n<10;++n)for(const shift of [false,true]){await keypad('keyDown',String(n),navKeys[n],shift,navVk[n]);await keypad('keyUp',String(n),navKeys[n],shift,navVk[n]);}
        await delay(4300);const afterPad=await snapshot();assert.equal(afterPad.lastRequestId,padPlay.lastRequestId,'Keypad navigation and released timers issue no audio command');assert.equal(afterPad.tracks[id].waveformId,padTake.tracks[id].waveformId);assert.equal(afterPad.tracks[id].length,padTake.tracks[id].length);assert.equal(afterPad.tracks[id].state,'playing');assert(afterPad.outputPeak>0.02,'Navigation preserves real playback');
        await keypad('keyDown',digit,digit,true);await keypad('keyUp',digit,nav,false,virtualKey);await state('stopped',id);
        await exactlyOne(()=>click(`#loop-${id} .loop-track-delete`),'Clean up keypad take');
    }
    const padEvents=await evaluate('window.padEvents');assert(padEvents.some(e=>e.code==='Numpad1'&&e.key==='1'&&e.shift),'Browser receives shifted keypad character');assert(padEvents.some(e=>e.code==='Numpad0'&&e.key==='Insert'),'Browser receives NumLock navigation');
    console.log('PASS: actual Shift+keypad record/finish/play/stop on original bank, all navigation keys ignored, NumLock-changing release and >4s PCM preservation');
    // Missed key-up: a long RECORD is intentional until a fresh >10s press.
    await evaluate('document.activeElement.blur()');
    const keyOne=async(type,autoRepeat=false)=>call('Input.dispatchKeyEvent',{type,code:'Digit1',key:'1',windowsVirtualKeyCode:49,autoRepeat});
    await keyOne('keyDown');const lostRelease=await state('recording');
    await delay(10100);let longRecording=await snapshot();assert.equal(longRecording.tracks[0].state,'recording','A long held RECORD is never automatically expired');assert.equal(longRecording.lastRequestId,lostRelease.lastRequestId,'Long hold cannot invent finish/cut/delete');
    await keyOne('keyDown',true);await delay(120);assert.equal((await snapshot()).lastRequestId,lostRelease.lastRequestId,'OS repeat after ten seconds remains ignored');
    await keyOne('keyDown');const recovered=await state('stopped');
    assert.equal(recovered.lastRequestId,lostRelease.lastRequestId+1,'Fresh key recovers lost release and finishes exactly once');assert(recovered.tracks[0].length>=480000,'Recovered keyboard recording retains over ten seconds of real input PCM');
    await keyOne('keyUp');await keyOne('keyDown');await keyOne('keyUp');
    const recoveredPlay=await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>0.02,'Recovered take produces nonzero native playback');assert.equal(recoveredPlay.tracks[0].waveformId,recovered.tracks[0].waveformId,'Recovery/playback preserves committed PCM');
    await delay(750);assert.equal((await snapshot()).lastRequestId,recoveredPlay.lastRequestId,'Old/released keyboard timers cannot touch recovered PCM');
    await exactlyOne(()=>click('#mod-menu button[data-i18n="CLEAR_ALL"]'),'Clean up recovered keyboard take');
    console.log('PASS: actual missed key-up, >10s RECORD remains held, OS-repeat ignored, fresh-key finish/play preserves nonzero native PCM and old timers stay cancelled');
    // Original LIVE loop headers are short-action targets sharing the real engine.
    if(!(await snapshot()).autoPlayAfterRecord){await click('#autoPlayAfterRecord');await wait(s=>s.autoPlayAfterRecord,'LIVE auto-play fixture');}
    await mode('off');await click('.main-tab-btn:nth-child(4)');
    assert.equal(await evaluate(`document.querySelectorAll('#live-loops-container > .loop').length`),20,'Original twenty LIVE loop cards');
    assert(await evaluate(`document.getElementById('ws-live').classList.contains('live-stopped')`));
    assert(await evaluate(`![...document.querySelectorAll('#live-loops-container *')].some(e=>[...e.attributes].some(a=>/^on/i.test(a.name)))`),'No legacy inline audio handlers in LIVE');
    await exactlyOne(()=>click('#live-loop-0 .loop-header'),'LIVE header records');await state('recording');
    assert(await evaluate(`document.getElementById('ws-live').classList.contains('live-recording')&&document.querySelector('#live-loop-0 .live-state-text').textContent==='RECORDING'`));
    await delay(220);await exactlyOne(()=>click('#live-loop-0 .loop-header'),'LIVE header finishes');
    const liveTake=await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>0.02,'LIVE captured audio plays');
    assert(await evaluate(`document.getElementById('ws-live').classList.contains('live-playing')&&document.querySelector('#live-loop-0 .live-state-text').textContent==='PLAYING'`));
    const liveScreenshot=await call('Page.captureScreenshot',{format:'png'});require('node:fs').writeFileSync(require('node:path').resolve(__dirname,`../build/native-live-loops-${process.argv[2]}.png`),Buffer.from(liveScreenshot.data,'base64'));
    await click('.main-tab-btn:nth-child(1)');await click('#loop-0 .track-name');
    const liveName='<tag> " Á 😀';await call('Input.insertText',{text:liveName});await call('Input.dispatchKeyEvent',{type:'keyDown',code:'Enter',key:'Enter',windowsVirtualKeyCode:13});await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Enter',key:'Enter',windowsVirtualKeyCode:13});
    await wait(s=>s.tracks[0].name===liveName,'Main view name reaches native session');await click('.main-tab-btn:nth-child(4)');
    assert.equal(await evaluate(`document.querySelector('#live-loop-0 .loop-header span:not(.live-state-text)').textContent`),liveName.replace(/"/g,'&quot;'),'Original LIVE updater name semantics');
    assert(await evaluate(`!document.querySelector('#live-loop-0 tag')`),'Names stay text and never become markup');
    await exactlyOne(()=>click('#live-loop-0-reverse'),'LIVE reverse control');let liveAfter=await wait(s=>s.tracks[0].reverse,'LIVE reverse acknowledged');
    assert(await evaluate(`document.getElementById('loop-0-reverse').checked`),'Main reverse mirrors LIVE');
    assert.equal(liveAfter.tracks[0].state,'playing');assert.equal(liveAfter.tracks[0].waveformId,liveTake.tracks[0].waveformId);assert.equal(liveAfter.tracks[0].length,liveTake.tracks[0].length);
    // LIVE loop strips control the same native gain/mute/solo, with real PCM.
    assert.equal(await evaluate(`document.querySelectorAll('#live-mastermix-container input[type=range][id^=live_mm_slider_l_]').length`),20,'Twenty native loop faders');
    assert(await evaluate(`document.getElementById('live_mm_vu_master')?.getAttribute('aria-label')==='Master pre-limiter performed mix level'`),'Bounded master strip present and native-bound');
    assert(await evaluate(`document.getElementById('live_mm_slider_in_0')?.getAttribute('aria-label')==='Input 0 volume'&&!!document.getElementById('live_mm_mute_in_0')`),'Bounded Input 0 strip present and native-bound');
    const liveInventory=await snapshot();
    assert.equal(await evaluate(`document.querySelectorAll('#live-drones-container > .synth-instance-wrapper').length`),liveInventory.drones.length,'Native LIVE drone cards match snapshot inventory');
    assert.equal(await evaluate(`document.querySelectorAll('#live-samplers-container > .synth-instance-wrapper').length`),liveInventory.samplers.length,'Native LIVE sampler cards match snapshot inventory');
    assert.equal(await evaluate(`document.querySelectorAll('#live-mastermix-container input[type=range][id^=live_mm_slider_d_]').length`),liveInventory.drones.length,'Native LIVE drone strips match snapshot inventory');
    assert.equal(await evaluate(`document.querySelectorAll('#live-mastermix-container input[type=range][id^=live_mm_slider_s_]').length`),liveInventory.samplers.length,'Native LIVE sampler strips match snapshot inventory');
    assert(await evaluate(`[...document.querySelectorAll('#live-mastermix-container [id^=live_mm_vu_d_],#live-mastermix-container [id^=live_mm_vu_s_]')].every(e=>e.getAttribute('aria-disabled')==='true')`),'Drone/sampler LIVE meters stay truthfully unavailable');
    assert(await evaluate(`[...document.querySelectorAll('#live-mastermix-container [id^=live_mm_solo_d_]')].every(e=>!e.disabled&&e.getAttribute('aria-pressed')==='false')`),'Drone solo controls enable with audio readiness and reflect accepted solo state');
    assert(await evaluate(`!document.querySelector('#live-mastermix-container [oninput],#live-mastermix-container [onclick],#live-mastermix-container [onwheel]')`),'Native event handlers only');
    await click('#live_mm_slider_l_0');
    const liveKey=async(key,code,keyCode)=>{await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:keyCode});await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:keyCode});};
    await liveKey('Home','Home',36);await wait(s=>s.tracks[0].volume===0&&s.outputPeak===0,'LIVE focused fader zero silences native PCM');
    await liveKey('End','End',35);await wait(s=>s.tracks[0].volume===2&&s.outputPeak>0.02,'LIVE focused fader maximum restores native PCM');
    assert.equal(await evaluate(`document.getElementById('live_mm_l_v_0').textContent`),'2.00');
    assert.equal(Number(await evaluate(`document.getElementById('loop-vol-slider-0').value`)),2,'Main fader mirrors LIVE');
    await exactlyOne(()=>click('#live_mm_mute_l_0'),'LIVE mute');await wait(s=>s.tracks[0].muted&&s.outputPeak===0,'LIVE M silences native PCM');
    assert.equal(await evaluate(`document.getElementById('live_mm_mute_l_0').getAttribute('aria-pressed')`),'true');
    await exactlyOne(()=>click('#live_mm_mute_l_0'),'LIVE unmute');await wait(s=>!s.tracks[0].muted&&s.outputPeak>0.02,'LIVE unmute recovers native PCM');
    await exactlyOne(()=>click('#live_mm_solo_l_1'),'LIVE solo empty second loop');await wait(s=>s.tracks[1].solo&&s.outputPeak===0,'Solo excludes the playing first loop');
    await exactlyOne(()=>click('#live_mm_solo_l_0'),'LIVE transfer solo');await wait(s=>s.tracks[0].solo&&!s.tracks[1].solo&&s.outputPeak>0.02,'Solo transfer restores native PCM');
    await exactlyOne(()=>click('#live_mm_solo_l_0'),'LIVE release solo');const liveMixed=await wait(s=>!s.tracks.some(t=>t.solo)&&s.outputPeak>0.02,'Solo release retains playback');
    assert.equal(liveMixed.tracks[0].waveformId,liveTake.tracks[0].waveformId);assert.equal(liveMixed.tracks[0].length,liveTake.tracks[0].length);assert.equal(liveMixed.tracks[0].undoCount,liveTake.tracks[0].undoCount,'Mixing never edits the recorded clip/history');
    await evaluate(`window.liveFaderIdentity=document.getElementById('live_mm_slider_l_0')`);await click('.main-tab-btn:nth-child(1)');await click('.main-tab-btn:nth-child(4)');
    assert(await evaluate(`window.liveFaderIdentity===document.getElementById('live_mm_slider_l_0')`),'Tab entry retains live slider edit ownership and listeners');
    const mixerScreenshot=await call('Page.captureScreenshot',{format:'png'});require('node:fs').writeFileSync(require('node:path').resolve(__dirname,`../build/native-live-mixer-${process.argv[2]}.png`),Buffer.from(mixerScreenshot.data,'base64'));
    console.log('PASS: LIVE original loop strips, focused gain zero/max, mute/unmute, solo transfer/release, shared main state, real silence/recovery PCM and unchanged clip/history at '+process.argv[2]);
    const liveEffects=await evaluate(`Array.from(document.querySelectorAll('#live-loop-0 input')).map(e=>({id:e.id,disabled:e.disabled}))`);
    const connectedEffects=['reverse','eq','compressor','arpDelay','distortion','overdrive','fuzz','delay','reverb','dusk','zigZ','griz'];
    for(const effect of connectedEffects)assert.equal(liveEffects.find(e=>e.id==='live-loop-0-'+effect)?.disabled,false,'Connected LIVE '+effect+' control enabled');
    const unported=liveEffects.filter(e=>!connectedEffects.some(name=>e.id==='live-loop-0-'+name));
    assert(unported.every(e=>e.disabled),'All remaining unported effects stay disabled');
    // LIVE drive toggles share the native T/O/F settings owner with the main view.
    assert.equal((await snapshot()).tracks[0].drives.distortion.enabled,false,'Drive starts bypassed');
    const driveMirror=()=>evaluate(`document.getElementById('loop-0-distortion').checked&&document.getElementById('live-loop-0-distortion').checked`);
    const driveOn=await exactlyOne(()=>click('#live-loop-0-distortion'),'LIVE distortion toggle');
    assert(driveOn.tracks[0].drives.distortion.enabled,'Native snapshot reports LIVE distortion enabled');
    await wait(s=>s.tracks[0].drives.distortion.enabled&&s.outputPeak>0.02,'Enabled distortion keeps native PCM');
    assert(await driveMirror(),'Main-view drive mirror follows LIVE toggle');
    const driveOff=await exactlyOne(()=>click('#live-loop-0-distortion'),'LIVE distortion restore');
    assert(!driveOff.tracks[0].drives.distortion.enabled,'Second click restores native drive state');
    await wait(s=>!s.tracks[0].drives.distortion.enabled&&s.outputPeak>0.02,'Bypassed distortion keeps native PCM');
    assert(!(await evaluate(`document.getElementById('loop-0-distortion').checked||document.getElementById('live-loop-0-distortion').checked`)),'Main-view mirror restores with LIVE');
    // The remaining shared drive kinds use that same native T/O/F owner.
    for(const kind of ['overdrive','fuzz']){
        assert.equal((await snapshot()).tracks[0].drives[kind].enabled,false,`${kind} starts bypassed`);
        const on=await exactlyOne(()=>click(`#live-loop-0-${kind}`),`LIVE ${kind} toggle`);
        assert(on.tracks[0].drives[kind].enabled,`Native snapshot reports LIVE ${kind} enabled`);
        await wait(s=>s.tracks[0].drives[kind].enabled&&s.outputPeak>0.02,`Enabled ${kind} keeps native PCM`);
        assert(await evaluate(`document.getElementById('loop-0-${kind}').checked&&document.getElementById('live-loop-0-${kind}').checked`),`Main-view ${kind} mirror follows LIVE toggle`);
        const off=await exactlyOne(()=>click(`#live-loop-0-${kind}`),`LIVE ${kind} restore`);
        assert(!off.tracks[0].drives[kind].enabled,`Second click restores native ${kind} state`);
        await wait(s=>!s.tracks[0].drives[kind].enabled&&s.outputPeak>0.02,`Bypassed ${kind} keeps native PCM`);
        assert(!(await evaluate(`document.getElementById('loop-0-${kind}').checked||document.getElementById('live-loop-0-${kind}').checked`)),`Main-view ${kind} mirror restores with LIVE`);
    }
    // EQ keeps its own native settings owner, also shared between LIVE and main.
    assert.equal((await snapshot()).tracks[0].equalizer.enabled,false,'EQ starts bypassed');
    const eqMirror=()=>evaluate(`document.getElementById('loop-0-eq').checked&&document.getElementById('live-loop-0-eq').checked`);
    const eqOn=await exactlyOne(()=>click('#live-loop-0-eq'),'LIVE EQ toggle');
    assert(eqOn.tracks[0].equalizer.enabled,'Native snapshot reports LIVE EQ enabled');
    await wait(s=>s.tracks[0].equalizer.enabled&&s.outputPeak>0.02,'Enabled EQ keeps native PCM');
    assert(await eqMirror(),'Main-view EQ mirror follows LIVE toggle');
    const eqOff=await exactlyOne(()=>click('#live-loop-0-eq'),'LIVE EQ restore');
    assert(!eqOff.tracks[0].equalizer.enabled,'Second click restores native EQ state');
    await wait(s=>!s.tracks[0].equalizer.enabled&&s.outputPeak>0.02,'Bypassed EQ keeps native PCM');
    assert(!(await evaluate(`document.getElementById('loop-0-eq').checked||document.getElementById('live-loop-0-eq').checked`)),'Main-view EQ mirror restores with LIVE');
    // The compressor keeps its own native settings owner, also shared between LIVE and main.
    assert.equal((await snapshot()).tracks[0].compressor.enabled,false,'Compressor starts bypassed');
    const compressorMirror=()=>evaluate(`document.getElementById('loop-0-compressor').checked&&document.getElementById('live-loop-0-compressor').checked`);
    const compressorOn=await exactlyOne(()=>click('#live-loop-0-compressor'),'LIVE compressor toggle');
    assert(compressorOn.tracks[0].compressor.enabled,'Native snapshot reports LIVE compressor enabled');
    await wait(s=>s.tracks[0].compressor.enabled&&s.outputPeak>0.02,'Enabled compressor keeps native PCM');
    assert(await compressorMirror(),'Main-view compressor mirror follows LIVE toggle');
    const compressorOff=await exactlyOne(()=>click('#live-loop-0-compressor'),'LIVE compressor restore');
    assert(!compressorOff.tracks[0].compressor.enabled,'Second click restores native compressor state');
    await wait(s=>!s.tracks[0].compressor.enabled&&s.outputPeak>0.02,'Bypassed compressor keeps native PCM');
    assert(!(await evaluate(`document.getElementById('loop-0-compressor').checked||document.getElementById('live-loop-0-compressor').checked`)),'Main-view compressor mirror restores with LIVE');
    // Delay keeps its own native settings owner, also shared between LIVE and main.
    // Read the real snapshot field and main-view mirror rather than assuming names.
    const delayStart=await snapshot();
    assert.equal(typeof delayStart.tracks[0].delay?.enabled,'boolean','Snapshot exposes tracks[0].delay.enabled');
    assert.equal(delayStart.tracks[0].delay.enabled,false,'Delay starts bypassed');
    assert(await evaluate(`!!document.getElementById('loop-0-delay')`),'Main-view delay mirror exists');
    const delayMirror=()=>evaluate(`document.getElementById('loop-0-delay').checked&&document.getElementById('live-loop-0-delay').checked`);
    const delayCounter=s=>s.tracks[0].delayRequestId;
    const delayOn=await exactlyOne(()=>click('#live-loop-0-delay'),'LIVE delay toggle',false,delayCounter,(before,after)=>after>before);
    assert(delayOn.tracks[0].delay.enabled,'Native snapshot reports LIVE delay enabled');
    await wait(s=>s.tracks[0].delay.enabled&&s.outputPeak>0.02,'Enabled delay keeps native PCM');
    assert(await delayMirror(),'Main-view delay mirror follows LIVE toggle');
    const delayOff=await exactlyOne(()=>click('#live-loop-0-delay'),'LIVE delay restore',false,delayCounter);
    assert(!delayOff.tracks[0].delay.enabled,'Second click restores native delay state');
    await wait(s=>!s.tracks[0].delay.enabled&&s.outputPeak>0.02,'Bypassed delay keeps native PCM');
    assert(!(await evaluate(`document.getElementById('loop-0-delay').checked||document.getElementById('live-loop-0-delay').checked`)),'Main-view delay mirror restores with LIVE');
    // Delay-owner commands share the processor request-id space but never enter
    // the loop engine's lastRequestId. Re-align it with one no-op volume command
    // (the same value) so the unchanged strict one-command checks below remain +1.
    const alignedVolume=(await snapshot()).tracks[0].volume;
    await exactlyOne(()=>evaluate(`(()=>{const e=document.getElementById('live_mm_slider_l_0');e.value=${JSON.stringify(String(alignedVolume))};e.dispatchEvent(new Event('input',{bubbles:true}));})()`),'Align shared request id after delay',false,s=>s.lastRequestId,(before,after)=>after>before);
    // Reverb keeps its own native settings owner, also shared between LIVE and main.
    // Read the real snapshot fields and main-view mirror rather than assuming names.
    const reverbStart=await snapshot();
    assert.equal(typeof reverbStart.tracks[0].reverb?.enabled,'boolean','Snapshot exposes tracks[0].reverb.enabled');
    assert.equal(reverbStart.tracks[0].reverb.enabled,false,'Reverb starts bypassed');
    assert.equal(typeof reverbStart.tracks[0].reverbRequestId,'number','Snapshot exposes tracks[0].reverbRequestId');
    assert(await evaluate(`!!document.getElementById('loop-0-reverb')`),'Main-view reverb mirror exists');
    const reverbMirror=()=>evaluate(`document.getElementById('loop-0-reverb').checked&&document.getElementById('live-loop-0-reverb').checked`);
    const reverbCounter=s=>s.tracks[0].reverbRequestId;
    const reverbOn=await exactlyOne(()=>click('#live-loop-0-reverb'),'LIVE reverb toggle',false,reverbCounter,(before,after)=>after>before);
    assert(reverbOn.tracks[0].reverb.enabled,'Native snapshot reports LIVE reverb enabled');
    await wait(s=>s.tracks[0].reverb.enabled&&s.tracks[0].reverbReady&&s.outputPeak>0.02,'Enabled reverb keeps native PCM');
    assert(await reverbMirror(),'LIVE and main-view reverb mirrors follow LIVE toggle');
    const reverbOff=await exactlyOne(()=>click('#live-loop-0-reverb'),'LIVE reverb restore',false,reverbCounter);
    assert(!reverbOff.tracks[0].reverb.enabled,'Second click restores native reverb state');
    await wait(s=>!s.tracks[0].reverb.enabled&&s.tracks[0].reverbReady&&s.outputPeak>0.02,'Bypassed reverb keeps native PCM');
    assert(!(await evaluate(`document.getElementById('loop-0-reverb').checked||document.getElementById('live-loop-0-reverb').checked`)),'Main-view reverb mirror restores with LIVE');
    // Reverb-owner commands share the processor request-id space but never enter
    // the loop engine's lastRequestId. Re-align it with one no-op volume command
    // (the same value) so the unchanged strict reverse-mirror checks below stay +1.
    const reverbAlignedVolume=(await snapshot()).tracks[0].volume;
    await exactlyOne(()=>evaluate(`(()=>{const e=document.getElementById('live_mm_slider_l_0');e.value=${JSON.stringify(String(reverbAlignedVolume))};e.dispatchEvent(new Event('input',{bubbles:true}));})()`),'Align shared request id after reverb',false,s=>s.lastRequestId,(before,after)=>after>before);
    // Dusk keeps its own native settings owner, also shared between LIVE and main.
    // Read the real snapshot fields and main-view mirror rather than assuming names.
    const duskStart=await snapshot();
    assert.equal(typeof duskStart.tracks[0].dusk?.enabled,'boolean','Snapshot exposes tracks[0].dusk.enabled');
    assert.equal(duskStart.tracks[0].dusk.enabled,false,'Dusk starts bypassed');
    assert.equal(typeof duskStart.tracks[0].duskRequestId,'number','Snapshot exposes tracks[0].duskRequestId');
    assert(await evaluate(`!!document.getElementById('loop-0-dusk')`),'Main-view dusk mirror exists');
    assert(!(await evaluate(`document.getElementById('loop-0-dusk').checked||document.getElementById('live-loop-0-dusk').checked`)),'LIVE and main-view dusk mirrors start bypassed');
    const duskMirror=()=>evaluate(`document.getElementById('loop-0-dusk').checked&&document.getElementById('live-loop-0-dusk').checked`);
    const duskCounter=s=>s.tracks[0].duskRequestId;
    const duskOn=await exactlyOne(()=>click('#live-loop-0-dusk'),'LIVE dusk toggle',false,duskCounter,(before,after)=>after>before);
    const duskDelta=duskOn.tracks[0].duskRequestId-duskStart.tracks[0].duskRequestId;
    console.log('Dusk first-click native request delta:',duskDelta);
    assert(duskDelta>=1,'LIVE dusk toggle advanced its native request by '+duskDelta);
    assert(duskOn.tracks[0].dusk.enabled,'Native snapshot reports LIVE dusk enabled');
    await wait(s=>s.tracks[0].dusk.enabled&&s.tracks[0].duskReady&&s.outputPeak>0.02,'Enabled dusk keeps native PCM');
    assert(await duskMirror(),'LIVE and main-view dusk mirrors follow LIVE toggle');
    const duskOff=await exactlyOne(()=>click('#live-loop-0-dusk'),'LIVE dusk restore',false,duskCounter);
    assert(!duskOff.tracks[0].dusk.enabled,'Second click restores native dusk state');
    await wait(s=>!s.tracks[0].dusk.enabled&&s.tracks[0].duskReady&&s.outputPeak>0.02,'Bypassed dusk keeps native PCM');
    assert(!(await evaluate(`document.getElementById('loop-0-dusk').checked||document.getElementById('live-loop-0-dusk').checked`)),'Main-view dusk mirror restores with LIVE');
    // Dusk-owner commands share the processor request-id space but never enter
    // the loop engine's lastRequestId. Re-align it with one no-op volume command
    // (the same value) so the unchanged strict reverse-mirror checks below stay +1.
    const duskAlignedVolume=(await snapshot()).tracks[0].volume;
    await exactlyOne(()=>evaluate(`(()=>{const e=document.getElementById('live_mm_slider_l_0');e.value=${JSON.stringify(String(duskAlignedVolume))};e.dispatchEvent(new Event('input',{bubbles:true}));})()`),'Align shared request id after dusk',false,s=>s.lastRequestId,(before,after)=>after>before);
    // Reverse mirror: a main-view drive toggle reaches the rebuilt LIVE card.
    await click('.main-tab-btn:nth-child(1)');
    const mainDriveOn=await exactlyOne(()=>click('#loop-0-distortion'),'Main distortion toggle');
    assert(mainDriveOn.tracks[0].drives.distortion.enabled,'Native snapshot reports main distortion enabled');
    await click('.main-tab-btn:nth-child(4)');
    assert(await evaluate(`document.getElementById('live-loop-0-distortion').checked`),'LIVE distortion mirrors main-view toggle');
    await click('.main-tab-btn:nth-child(1)');
    const mainDriveOff=await exactlyOne(()=>click('#loop-0-distortion'),'Main distortion restore');
    assert(!mainDriveOff.tracks[0].drives.distortion.enabled,'Second main click restores native drive state');
    await click('.main-tab-btn:nth-child(4)');
    assert(!(await evaluate(`document.getElementById('live-loop-0-distortion').checked`)),'LIVE distortion mirror restores with main view');
    // Reverse mirror once for EQ: a main-view toggle reaches the LIVE card.
    await click('.main-tab-btn:nth-child(1)');
    const mainEqOn=await exactlyOne(()=>click('#loop-0-eq'),'Main EQ toggle');
    assert(mainEqOn.tracks[0].equalizer.enabled,'Native snapshot reports main-view EQ enabled');
    await click('.main-tab-btn:nth-child(4)');
    assert(await evaluate(`document.getElementById('live-loop-0-eq').checked`),'LIVE EQ mirrors main-view toggle');
    await exactlyOne(()=>click('#live-loop-0-eq'),'LIVE EQ restore after main-view toggle');
    await wait(s=>!s.tracks[0].equalizer.enabled&&s.outputPeak>0.02,'Bypassed EQ keeps native PCM after reverse mirror');
    assert(!(await evaluate(`document.getElementById('loop-0-eq').checked||document.getElementById('live-loop-0-eq').checked`)),'EQ mirrors clear after reverse-direction restore');
    // The old four-effect whitelist predates the native ports. Keep the
    // disabled-effect guard non-vacuous by explicitly retaining unported H in
    // this chain, then restore its original routing without editing the clip.
    const beforeHarmonyGuard=await snapshot(),guardOrder=beforeHarmonyGuard.tracks[0].signalChain;
    const guardRoute=order=>evaluate(`AionNative.request(${JSON.stringify({operation:'signalChain',action:'set',track:0,order,generation:beforeHarmonyGuard.generation,expiresAt:Date.now()+4000})})`);
    assert((await guardRoute(guardOrder+'H')).ok);
    await wait(s=>s.tracks[0].signalChain.includes('H'),'unported H retained in native routing');
    for(let n=0;n<80&&!await evaluate(`!!document.getElementById('live-loop-0-harmony')`);++n)await delay(25);
    assert(await evaluate(`document.getElementById('live-loop-0-harmony')?.disabled===true`),'Unported LIVE Harmony remains visibly disabled');
    assert((await guardRoute(guardOrder)).ok);
    await wait(s=>s.tracks[0].signalChain===guardOrder,'restore route after unavailable-control guard');
    const beforeLiveLabel=await snapshot();await click('#live-loop-0 .loop-controls span span');await delay(180);assert.equal((await snapshot()).lastRequestId,beforeLiveLabel.lastRequestId,'Nested effect label never toggles transport');
    await exactlyOne(()=>click('#live-loop-0 .loop-header'),'LIVE header stops');const liveStop=await state('stopped');assert.equal(liveStop.tracks[0].waveformId,liveTake.tracks[0].waveformId);assert.equal(liveStop.tracks[0].undoCount,liveTake.tracks[0].undoCount);
    await keyOne('keyDown');await keyOne('keyUp');await wait(s=>s.tracks[0].state==='playing'&&s.outputPeak>0.02,'Existing keyboard plays from LIVE');
    await keyOne('keyDown');await keyOne('keyUp');await state('stopped');
    const beforeLiveTabs=await snapshot();await click('.main-tab-btn:nth-child(1)');await delay(180);assert.equal((await snapshot()).lastRequestId,beforeLiveTabs.lastRequestId,'Tab changes never send audio commands');
    await exactlyOne(()=>click('#loop-0 .loop-track-delete'),'Clean up LIVE recording');await state('empty');
    console.log('PASS: original LIVE twenty loop cards, real header record/finish/play/stop and keyboard, text names, reverse/shared state, disabled effects and nonzero PCM/clip/history preservation');
    assert.deepEqual(await evaluate('window.mouseErrors'),[],'No browser gesture exceptions');assert.deepEqual(runtimeErrors,[],'No runtime exceptions across editor reload');
    console.log('PASS: real mouse/header arm, cancel, record, native PCM playback, Start drag/Q/nudges, STUT hold/outside-release/blur/queued-cancel, nested-control isolation, STATIC queued play/stop and DYNAMIC finish/second tap, auto-play off, rapid record/finish/play, held STOP quick-deletes; FINISH/CANCEL/RECORD preserve PCM; no device opened');
    ws.close();
})().catch(e=>{console.error(e);socket?.close();process.exitCode=1;});
