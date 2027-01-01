const fs=require('node:fs');
const path=require('node:path');
const output=path.resolve(__dirname,'../build');
fs.mkdirSync(output,{recursive:true});
const assert=require('node:assert/strict');
// Presentation fixtures intercept the wire before the bridge decoder. Decode
// the versioned envelope before applying the existing fixture mutations; all
// original receipt/state/assertion coverage is retained.
const nativeFixtureEnvelope = `((message)=>{if(typeof message.result==='string'&&message.result.startsWith('aion-json-v1:'))message.result=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(Uint8Array.from(atob(message.result.slice(13)),c=>c.charCodeAt(0))));return message;})(JSON.parse(payload))`;
let debugSocket;
const delay=ms=>new Promise(r=>setTimeout(r,ms));
(async()=>{
 const defaultSamplerChain='QCTFODBKZG';
 const startup={exceptions:[],navigations:[],consoleErrors:[],lastError:null,target:null,targetList:null,page:null};
 let target;const targetDeadline=Date.now()+120000;
 while(Date.now()<targetDeadline&&!target){
  try{
   const list=await(await fetch('http://127.0.0.1:9234/json')).json();
   startup.targetList=list.map(t=>({type:t.type,url:t.url}));
   // Wait for the committed application target; the transient about:blank
   // target exists before navigation and its CDP socket closes on commit.
   target=list.find(t=>t.type==='page'&&t.url.startsWith('https://juce.backend'));
  }catch{}
  if(!target)await delay(250);
 }
 startup.target=target?{url:target.url,title:target.title}:null;
 assert(target,'Native WebView2 page not found within 120s: '+JSON.stringify(startup));
 const ws=debugSocket=new WebSocket(target.webSocketDebuggerUrl);await new Promise((r,j)=>{ws.addEventListener('open',r,{once:true});ws.addEventListener('error',j,{once:true});});
 let seq=0;const requests=new Map();const dialogQueue=[];let lastDialog=null;
 ws.addEventListener('message',event=>{
  const reply=JSON.parse(event.data);
  if(reply.method==='Runtime.exceptionThrown'){
   const d=reply.params.exceptionDetails;
   if(startup.exceptions.length<20)startup.exceptions.push({text:d?.text,exception:d?.exception?.description,url:d?.url,line:d?.lineNumber,column:d?.columnNumber});
  }else if(reply.method==='Runtime.consoleAPICalled'&&['error','warning','assert'].includes(reply.params.type)){
   if(startup.consoleErrors.length<20)startup.consoleErrors.push(reply.params.args?.map(a=>a.value??a.description??a.type));
  }else if(reply.method==='Page.frameNavigated'&&!reply.params.frame.parentId){
   if(startup.navigations.length<40)startup.navigations.push(reply.params.frame.url);
  }else if(reply.method==='Page.loadEventFired'){
   if(startup.navigations.length<40)startup.navigations.push('load');
  }
  if(reply.method==='Page.javascriptDialogOpening'){
   const handler=dialogQueue.shift();
   if(handler){
    lastDialog={type:reply.params.type,message:reply.params.message,defaultPrompt:reply.params.defaultPrompt};
    call('Page.handleJavaScriptDialog',{accept:!!handler.accept,promptText:handler.promptText||''}).catch(()=>{});
   }
   return;
  }
  if(reply.id&&requests.has(reply.id)){requests.get(reply.id)(reply);requests.delete(reply.id);}
 });
 const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++seq;const timer=setTimeout(()=>{requests.delete(id);reject(Error('CDP timeout '+method));},10000);requests.set(id,reply=>{clearTimeout(timer);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});ws.send(JSON.stringify({id,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 await call('Page.enable');
 await call('Runtime.enable');
 await call('Emulation.setFocusEmulationEnabled',{enabled:true});
 // Readiness is the actual application document: the page target may exist
 // and report the resource-root URL before navigation commits, and a heavily
 // loaded host can delay that commit. Wait for the real completed document and
 // its native bootstrap markers rather than a fixed short card poll, while
 // still failing with URL/readyState/script/navigation/exception diagnostics.
 const probeState=async()=>{
  const r=await call('Runtime.evaluate',{expression:`(()=>{const lc=document.getElementById('loopContainer');return {href:location.href,readyState:document.readyState,title:document.title,cards:document.querySelectorAll('#loopContainer > div').length,status:document.getElementById('native-status')?.textContent??null,hasStatus:!!document.getElementById('native-status'),native:typeof window.AionNative?.request,juce:typeof window.__JUCE__,backend:typeof window.__JUCE__?.backend};})()`,awaitPromise:true,returnByValue:true});
  if(r.exceptionDetails)throw Error(JSON.stringify(r.exceptionDetails));
  return r.result.value;
 };
 let info,probe=null;const readinessDeadline=Date.now()+120000;
 while(Date.now()<readinessDeadline){
  try{probe=await probeState();}catch(error){startup.lastError=String(error?.message??error);await delay(100);continue;}
  startup.page=probe;
  if(probe.href.startsWith('https://juce.backend/')&&probe.readyState==='complete'&&probe.cards===20&&probe.native==='function'){
   info={cards:probe.cards,status:probe.status,native:probe.native};break;
  }
  await delay(100);
 }
 if(!info)info=probe?{cards:probe.cards,status:probe.status,native:probe.native}:{cards:0,status:undefined,native:'undefined'};
 assert.equal(info.cards,20,JSON.stringify({info,startup}));
 assert.equal(info.native,'function',JSON.stringify({info,startup}));
 if(process.env.AION_CLI_PYTHON&&process.env.AION_CLI_DIR){
  const {execFileSync}=require('node:child_process');
  const cli=(...args)=>JSON.parse(execFileSync(process.env.AION_CLI_PYTHON,
   [path.resolve(__dirname,'../tools/aion.py'),'--root',process.env.AION_CLI_DIR,...args],{encoding:'utf8',timeout:15000}));
  const instances=cli('instances');assert.equal(instances.length,1,'Actual Standalone owns one CLI endpoint');
  const native=await evaluate(`window.AionNative.request({operation:'snapshot'})`),external=cli('status');
  assert(external.ok&&external.generation===native.generation,'External CLI and actual WebView share the same processor generation');
  const meterFields=['meterRmsLeft','meterRmsRight','meterPeakLeft','meterPeakRight','meterClipped'];
  assert.deepEqual(external.tracks.map(t=>meterFields.map(key=>t[key])),native.tracks.map(t=>meterFields.map(key=>t[key])),'External CLI status exposes the same transient strip meter measurements as the native snapshot');
  assert(native.tracks.every(t=>meterFields.every(key=>key==='meterClipped'?t[key]===false:Number.isFinite(t[key])&&t[key]>=0)),'Empty native strips publish finite zero meter state');
  assert(cli('parameter','masterGain',String(native.masterGain)).ok,'External CLI reaches the actual Standalone parameter handler');
  // External CLI path shares the same fresh drone default order and
  // effect-only preservation as the GUI (restored before UI checks).
  const cliDrone=cli('drone','get','0');
  assert.equal(cliDrone.drone.signalChain,'QCATFODBVKZG','External CLI reports canonical fresh drone display order');
  assert.equal(cliDrone.drone.chain.order,'QCATFODBVKZG','External CLI reports matching native fresh drone chain order');
  assert(cli('request',JSON.stringify({operation:'drone',action:'chainSet',id:9,effect:'equalizer',enabled:true})).ok,'External CLI effect-only drone enable accepted');
  let cliDroneState=null;
  for(let n=0;n<80;++n){cliDroneState=cli('drone','get','9').drone;if(cliDroneState.chain.equalizer.enabled&&cliDroneState.chain.order==='QCATFODBVKZG')break;await delay(50);}
  assert(cliDroneState.chain.equalizer.enabled&&cliDroneState.signalChain==='QCATFODBVKZG'&&cliDroneState.chain.order==='QCATFODBVKZG','External CLI effect-only enable preserves canonical drone order');
  assert(cli('request',JSON.stringify({operation:'drone',action:'chainSet',id:9,effect:'equalizer',enabled:false})).ok,'External CLI effect-only drone disable accepted');
  for(let n=0;n<80;++n){cliDroneState=cli('drone','get','9').drone;if(!cliDroneState.chain.equalizer.enabled&&cliDroneState.chain.order==='QCATFODBVKZG')break;await delay(50);}
  assert(!cliDroneState.chain.equalizer.enabled&&cliDroneState.signalChain==='QCATFODBVKZG'&&cliDroneState.chain.order==='QCATFODBVKZG','External CLI effect-only disable preserves canonical drone order');
  const initialEq=native.mixer.inputs[0].fxSlots?.find(s=>s.slot===0);
  const inputEq={operation:'mixer',action:'fx',inputId:0,slot:0,generation:native.generation,backend:'native:eq',enabled:false,parameters:{p1Gain:3}};
  try{
   assert(cli('request',JSON.stringify(inputEq)).ok,'External CLI input EQ update accepted');
   const eqState=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.equal(eqState.mixer.inputs[0].fxSlots.find(s=>s.slot===0).parameters.p1Gain,3,'CLI and WebView share input EQ state');
  }finally{
   const restore=initialEq?{backend:initialEq.backend,enabled:initialEq.enabled,parameters:initialEq.parameters}:{backend:'empty'};
   assert(cli('request',JSON.stringify({operation:'mixer',action:'fx',inputId:0,slot:0,generation:cli('status').generation,...restore})).ok,'CLI restores its test EQ slot');
  }
  console.log('PASS: actual Standalone automatic CLI registration, external instance/status/parameter roundtrip and shared WebView processor generation');
 }
 // A centered marquee must still left-align its preformatted rows internally.
 for(const width of [800,1200]){
  await call('Emulation.setDeviceMetricsOverride',{width,height:900,deviceScaleFactor:1,mobile:false});await delay(150);
  const logoGrid=await evaluate(`(()=>{const e=document.querySelector('#header .rainbow-text'),node=e.firstChild,lines=node.textContent.split('\\n');let offset=0;const x=[];for(const line of lines){if(line.length>40&&line.includes('█')){const r=document.createRange();r.setStart(node,offset+20);r.setEnd(node,offset+21);x.push(r.getBoundingClientRect().x);}offset+=line.length+1;}return {x,align:getComputedStyle(e).textAlign,right:e.getBoundingClientRect().right,viewport:document.documentElement.clientWidth};})()`);
  assert(logoGrid.x.length>10,'Measure actual ASCII rows');assert.equal(logoGrid.align,'left');assert(Math.max(...logoGrid.x)-Math.min(...logoGrid.x)<1,'Same ASCII column must have the same x coordinate: '+JSON.stringify(logoGrid));assert(logoGrid.right<=logoGrid.viewport+1,'Logo fits viewport');
 }
 await call('Emulation.clearDeviceMetricsOverride');await delay(150);

 const manual=await evaluate(`['en','es','pt'].map(language=>({language,text:document.getElementById('native-hold-manual-'+language)?.textContent,parent:document.getElementById('native-hold-manual-'+language)?.parentElement.id}))`);
 assert(manual.every(m=>m.text?.includes('4 s')&&m.text.includes('600 ms')&&m.text.includes('Undo/Redo')&&m.text.includes('FINISH')&&m.parent==='manual-'+m.language),'Quick-delete instructions must be in all three original manual panels: '+JSON.stringify(manual));
 assert(manual.every(m=>m.text.includes('WAV')&&m.text.includes('PCM16')),'Waveform export instructions in all three existing manual panels');
 const manualPageLayout=await evaluate(`(()=>{const page=document.getElementById('native-manual-page'),section=document.getElementById('part5'),open=document.getElementById('native-manual-open'),back=document.getElementById('native-manual-back');return {open:!!open&&open.closest('#header')===document.getElementById('header'),openLabel:open?.getAttribute('aria-label'),openText:open?.textContent.trim(),back:!!back,pageHidden:!!page?.hidden,pageVisible:!!page&&page.getBoundingClientRect().height>0,sectionInside:!!page&&page.contains(section),notInMain:!document.getElementById('main')?.contains(section),tabs:[...document.querySelectorAll('.manual-tab-btn')].map(b=>b.textContent.trim()),contents:['en','es','pt'].map(l=>({id:l,text:document.getElementById('manual-'+l)?.textContent.length||0})),hotkeys:['manual-hotkeys-list','manual-hotkeys-list-es','manual-hotkeys-list-pt'].map(id=>!!document.getElementById(id)),uniqueHotkeys:new Set(['manual-hotkeys-list','manual-hotkeys-list-es','manual-hotkeys-list-pt'].map(id=>document.getElementById(id))).size===3};})()`);
 assert(manualPageLayout.open&&manualPageLayout.openText==='?'&&manualPageLayout.openLabel&&manualPageLayout.back,'header ? button opens dedicated manual page with return navigation: '+JSON.stringify(manualPageLayout));
 assert(manualPageLayout.pageHidden&&!manualPageLayout.pageVisible,'manual page starts hidden outside the performance scroll');
 assert(manualPageLayout.sectionInside&&manualPageLayout.notInMain,'existing manual section moved out of main performance scroll into dedicated page');
 assert.deepEqual(manualPageLayout.tabs,['English','Español','Português'],'manual language tabs preserved');
 assert(manualPageLayout.contents.every(item=>item.text>1000)&&manualPageLayout.hotkeys&&manualPageLayout.uniqueHotkeys,'all EN/ES/PT manual content and hotkey list IDs preserved');
 const visible=await evaluate(`({overlay:!!document.getElementById('startOverlay'),text:document.getElementById('native-status').textContent,mainVisible:document.getElementById('native-master').getBoundingClientRect().height>0})`);
 assert(!visible.overlay&&visible.mainVisible,JSON.stringify(visible));
 assert(await evaluate(`!document.getElementById('loopContainer').textContent.includes('undefined')`),'Missing renderer field');assert(!visible.text.includes('\u00c3'),'Garbled native status text');
 const snapshot=await evaluate(`AionNative.request({operation:'snapshot'})`);assert(snapshot.ok&&snapshot.tracks.length===20);
 const routing=await evaluate(`AionNative.request({operation:'midiDevices'})`);
 assert(routing.ok&&routing.standalone&&routing.deviceWatchRequested,'Actual Standalone retains OS MIDI hotplug watching');
 assert.equal(snapshot.hostTransport.available,true,'JUCE Standalone supplies a partial device playhead');
 for(const key of ['bpm','ppq','numerator','denominator','loopStartPpq','loopEndPpq','barStartPpq'])assert.equal(snapshot.hostTransport[key],null,'Unavailable musical host field crosses real native IPC as null: '+key);
 assert(Number.isSafeInteger(snapshot.hostTransport.samplePosition)&&snapshot.hostTransport.samplePosition>=0&&Number.isFinite(snapshot.hostTransport.seconds)&&Math.abs(snapshot.hostTransport.seconds-snapshot.hostTransport.samplePosition/snapshot.sampleRate)<1e-9,'Standalone publishes actual device sample/seconds position');
 for(const key of ['playing','recording','looping'])assert.equal(snapshot.hostTransport[key],false,'Standalone device counters do not fabricate DAW transport flags');
 assert(Number.isSafeInteger(snapshot.hostTransport.callbackFrame)&&snapshot.hostTransport.callbackFrame<=snapshot.frame,'Host observation retains callback-start stamp through real IPC');

 assert(snapshot.tracks.every(t=>t.state==='empty'),'Smoke test must not capture audio');
 assert(await evaluate(`!document.getElementById('loop-start-slider-0').disabled`),'Original Start slider enabled');
 await evaluate(`(()=>{const s=document.getElementById('loop-start-slider-0');s.value='0.333';s.dispatchEvent(new Event('input',{bubbles:true}));s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
 let phaseSnapshot;
 for(let n=0;n<50;++n){phaseSnapshot=await evaluate(`AionNative.request({operation:'snapshot'})`);if(phaseSnapshot.tracks[0].startDelay===0.333&&phaseSnapshot.lastRequestId>=snapshot.lastRequestId+2)break;await delay(50);}
 assert.equal(phaseSnapshot.tracks[0].startDelay,0.333);assert.equal(phaseSnapshot.tracks[0].state,'empty');assert.equal(phaseSnapshot.tracks[0].phaseApplyFrame,0);assert(!phaseSnapshot.rejected,'Start release on empty is a harmless no-op');
 for(const value of [-2,-0.5,0,0.5,2,'bad']){
  const bad=await evaluate(`AionNative.request(${JSON.stringify({operation:'loop',action:'nudgeStart',track:0,generation:snapshot.generation,expiresAt:Date.now()+3000,value})})`);
  assert(!bad.ok,'Only exact signed nudge directions accepted by IPC');
 }
 // Effect transactions share the processor ID allocator. Observe the actual
 // gesture receipt rather than assuming its ID is last snapshot + 1. Keep
 // exact acknowledgement and single-dispatch checks; do not alter replies.
 await evaluate(`(()=>{const backend=__JUCE__.backend,original=backend.emitEvent,oracle=window.phaseReceiptOracle={calls:[]};backend.addEventListener('__juce__complete',message=>{const call=oracle.calls.find(c=>c.id===message.promiseId);if(call)call.reply=message.result;});backend.emitEvent=function(event,message){const request=message?.params?.[0];if(event==='__juce__invoke'&&request?.operation==='loop'&&['nudgeStart','quantizeStart'].includes(request.action))oracle.calls.push({id:message.resultId,action:request.action,track:request.track,value:request.value});return original.call(this,event,message);};oracle.restore=()=>{backend.emitEvent=original;};})()`);
 const phaseReceipt=async(index,action,value)=>{
  let observed;
  for(let n=0;n<50;++n){observed=await evaluate(`window.phaseReceiptOracle.calls`);if(observed[index]?.reply)break;await delay(50);}
  assert.equal(observed.length,index+1,'One native dispatch per phase gesture');
  const call=observed[index];assert.equal(call.action,action);assert.equal(call.track,0);assert.equal(call.value,value);assert(call.reply?.ok&&Number.isSafeInteger(call.reply.requestId),'Gesture has an accepted exact native receipt');
  return call.reply.requestId;
 };
 let phaseIndex=0;
 for(const direction of [-1,1]){
  const before=phaseSnapshot.lastRequestId;
  assert(await evaluate(`!document.querySelector('#loop-0 [aria-label="Nudge loop start ${direction<0?'left':'right'}"]').disabled`),'Original nudge enabled');
  await evaluate(`document.querySelector('#loop-0 [aria-label="Nudge loop start ${direction<0?'left':'right'}"]').click()`);
  const receipt=await phaseReceipt(phaseIndex++,'nudgeStart',direction);assert(receipt>before);
  for(let n=0;n<50;++n){phaseSnapshot=await evaluate(`AionNative.request({operation:'snapshot'})`);if(phaseSnapshot.lastRequestId>=receipt)break;await delay(50);}
  assert.equal(phaseSnapshot.lastRequestId,receipt);assert(!phaseSnapshot.rejected);assert.equal(phaseSnapshot.tracks[0].state,'empty');assert.equal(phaseSnapshot.tracks[0].startDelay,0.333);assert.equal(phaseSnapshot.tracks[0].phaseApplyFrame,0);
 }
 const qBefore=phaseSnapshot.lastRequestId;
 assert(await evaluate(`!document.querySelector('#loop-0 button[title="Quantize Start to 16th Note"]').disabled`),'Original Q button enabled');
 await evaluate(`document.querySelector('#loop-0 button[title="Quantize Start to 16th Note"]').click()`);
 const qReceipt=await phaseReceipt(phaseIndex++,'quantizeStart',0);assert(qReceipt>qBefore);
 for(let n=0;n<50;++n){phaseSnapshot=await evaluate(`AionNative.request({operation:'snapshot'})`);if(phaseSnapshot.lastRequestId>=qReceipt)break;await delay(50);}
 assert.equal(phaseSnapshot.lastRequestId,qReceipt);assert(!phaseSnapshot.rejected);assert.equal(phaseSnapshot.tracks[0].state,'empty');assert.equal(phaseSnapshot.tracks[0].startDelay,0.333);assert.equal(phaseSnapshot.tracks[0].phaseApplyFrame,0);
 await evaluate(`window.phaseReceiptOracle.restore()`);
 assert((await evaluate(`AionNative.request({operation:'loop',action:'startDelay',track:0,generation:${snapshot.generation},expiresAt:Date.now()+3000,value:0})`)).ok);

 assert(await evaluate(`document.getElementById('btnGlobalUndo').disabled&&document.getElementById('btnGlobalRedo').disabled&&[...document.querySelectorAll('#loopContainer button')].filter(b=>['UNDO','REDO'].includes(b.textContent.trim())).every(b=>b.disabled)`),'Empty history controls are disabled');
 const layout=await evaluate(`({extraPanel:!!document.getElementById('native-mode'),masterInOriginal:!!document.querySelector('#mod-master #native-master'),inputInOriginal:!!document.querySelector('#mod-input #native-monitor'),stopInOriginal:!!document.querySelector('#mod-menu #native-stop-all'),syncMode:document.querySelector('input[name=syncMode]:checked').value,syncEnabled:[...document.querySelectorAll('input[name=syncMode]')].every(e=>!e.disabled)})`);
 assert(!layout.extraPanel&&layout.masterInOriginal&&layout.inputInOriginal&&layout.stopInOriginal&&layout.syncEnabled&&layout.syncMode===['off','static','dynamic'][snapshot.syncMode],JSON.stringify(layout));
 {
  // Native INPUT strip controls, meters and the shared regular-effect panels
  // reused through explicit input placement target adapters.
  const nativeRequest=fields=>evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({...${JSON.stringify(fields)},generation:s.generation});})()`);
  const waitFor=async(expression,label,attempts=160)=>{for(let n=0;n<attempts;++n){if(await evaluate(expression))return;await delay(50);}assert.fail('Timed out: '+label);};
  const editElement=async(selector,value,event='change')=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing control '+${JSON.stringify(selector)});e.focus();e.value=${JSON.stringify(value)};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}));return e.value;})()`);
  const originalInputState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  const originalSlots=originalInputState.mixer?.inputs?.[0]?.fxSlots||[];
  const originalTrackFx=JSON.stringify(originalInputState.tracks.map(t=>({equalizer:t.equalizer,compressor:t.compressor,delay:t.delay,drives:t.drives,reverb:t.reverb,dusk:t.dusk})));
  const inputPresetPrefix='SMOKE SHARED '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
  let temporaryInputPreset=null;
  await evaluate(`(()=>{document.querySelectorAll('.main-tab-btn')[4]?.click();document.getElementById('native-inputs-tab-btn')?.click();})()`);
  await waitFor(`document.getElementById('ws-inputs-plugins')?.classList.contains('active')&&document.getElementById('native-inputs-panel')?.classList.contains('active')&&document.getElementById('native-input-trim')?.getBoundingClientRect().height>0`,'Inputs & Plugins workspace Inputs visible');
  {
   const strip=await evaluate(`(()=>{const el=id=>document.getElementById(id),input=document.getElementById('inputTracksContainer'),panel=document.getElementById('native-input-fx-panel');return {
    present:['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo','native-monitor-level','native-monitor','native-input-meter','native-input-capture-indicator','native-input-capture-warning'].every(id=>!!el(id)),
    enabled:['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo','native-monitor-level','native-monitor'].every(id=>!el(id).disabled),
    duplicateRecordingAbsent:!el('native-rec-meter')&&!el('native-record-master')&&!el('native-record-master-status'),
    meter:el('native-input-meter').textContent,
    stripFx:['native-input-fx-open','native-input-fx-chain','native-input-chain-preset','native-input-fx-preset','native-input-fx-links'].map(id=>{const e=el(id);return {id,exists:!!e,inStrip:!!e&&!!input.querySelector('#'+id),visible:!!e&&e.getBoundingClientRect().height>0};}),
    inlineFx:['native-input-fx-slot','native-input-eq-enabled','native-input-eq-p1Gain','native-input-eq-reset-flat','native-input-compressor-enabled','native-input-compressor-preset','native-input-compressor-threshold','native-input-delay-enabled','native-input-delay-preset','native-input-delay-time','native-input-delay-sync','native-input-drive-enabled','native-input-drive-preset','native-input-drive-amount','native-input-reverb-enabled','native-input-reverb-preset','native-input-reverb-volume','native-input-dusk-enabled','native-input-dusk-preset','native-input-dusk-time'].filter(id=>!!el(id)).length,
    linkCount:input.querySelectorAll('#native-input-fx-links input').length,
    panelPresent:!!document.querySelector('#fx-controls-container > #native-input-fx-panel')&&!!panel,panelVisible:!!panel&&panel.getBoundingClientRect().height>0};})()`);
   assert(strip.present&&strip.enabled,JSON.stringify(strip));
   assert(strip.duplicateRecordingAbsent,'duplicate recording UI is removed from MASTER OUTPUT/VU and paper REC meter is not injected into INPUT: '+JSON.stringify(strip));
   assert(strip.meter.includes('INPUT METER'),JSON.stringify(strip));
   const stripLinks=strip.stripFx.at(-1);
   assert(strip.stripFx.slice(0,-1).every(control=>control.exists&&control.inStrip&&control.visible),'input strip carries visible FX, CHAIN, chain preset and full preset controls: '+JSON.stringify(strip.stripFx));
   assert(stripLinks.exists&&stripLinks.inStrip,'input strip carries its letter-links container: '+JSON.stringify(strip.stripFx));
   if(originalSlots.length===0){
    assert.equal(strip.linkCount,0,'empty input FX chain has no letter links: '+JSON.stringify(strip));
   }else{
    assert(stripLinks.visible,'input strip letter links are visible when input FX placements exist: '+JSON.stringify(strip.stripFx));
    assert.equal(strip.linkCount,originalSlots.length,'input strip exposes one link/toggle per existing input FX placement: '+JSON.stringify(strip));
   }
   assert.equal(strip.inlineFx,0,'no input-only sliders/cards remain inline or in the document');
   assert(strip.panelPresent&&!strip.panelVisible,'shared input panel lives in Effects Controls and starts hidden under track scope');
  }
  try{
   // Chain order through the actual input strip; rejected chain restores focus.
   await editElement('#native-input-fx-chain','QCDT');
   await evaluate(`document.getElementById('native-input-fx-chain').blur()`);
   await waitFor(`(()=>{const chain=document.getElementById('native-input-fx-chain'),toggles=[...document.querySelectorAll('#native-input-fx-links input')],links=[...document.querySelectorAll('#native-input-fx-links .effect-link')];if(!chain||chain.value!=='QCDT'||toggles.length!==4||links.length!==4)return false;const letters=links.map(e=>e.dataset.letter).join(''),placed=links.filter(e=>e.dataset.placed==='true').map(e=>e.dataset.letter).sort().join('');return links.map(e=>(e.textContent||'').trim()).join(' ')==='eQ Comp Dlay disTr'&&letters==='QCDT'&&placed==='CDQT'&&links.every(e=>e.dataset.placed==='true')&&toggles.every(e=>e.dataset.placed==='true');})()`,'input chain field QCDT rendered links');
   const inputRow=await evaluate(`(()=>{const container=document.getElementById('native-input-fx-links'),toggles=[...document.querySelectorAll('#native-input-fx-links input')],links=[...document.querySelectorAll('#native-input-fx-links .effect-link')];return {toggles:toggles.length,labels:links.map(e=>e.textContent).join(' '),placed:links.filter(e=>e.dataset.placed==='true').map(e=>e.dataset.letter).sort().join(''),marked:toggles.every(t=>t.dataset.placed==='true'||t.dataset.placed==='false'),visible:!!container&&container.getBoundingClientRect().height>0&&toggles.every(e=>e.getBoundingClientRect().height>0)&&links.every(e=>e.getBoundingClientRect().height>0)};})()`);
   assert.equal(inputRow.toggles,4,'input strip exposes one link/toggle per chain member');
   assert(inputRow.visible,'input strip letter links and toggles are visible once chain members exist: '+JSON.stringify(inputRow));
   assert.equal(inputRow.labels,'eQ Comp Dlay disTr','input strip keeps regular toggle labels in chain order');
   assert.equal(inputRow.placed,'CDQT','placed toggles mark exactly the QCDT chain');
   assert(inputRow.marked,'every chain toggle carries a placed marker');
   assert.equal(await evaluate(`document.querySelector('#native-input-fx-links input').getAttribute('aria-label')`),'Input EQ placement 1 enabled');
   await waitFor(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===4`,'four shared regular input panels');
   const reused=await evaluate(`(()=>{
    const panel=document.getElementById('native-input-fx-panels');
    const wrappers=[...panel.querySelectorAll('.input-fx-placement')];
    const effects=wrappers.map(w=>({slot:w.dataset.inputSlot,backend:w.dataset.backend,key:w.dataset.effect,module:w.querySelector('.retro-module')?.dataset.fxScope,moduleKey:w.querySelector('.retro-module')?.dataset.effectKey,moduleSlot:w.querySelector('.retro-module')?.dataset.inputSlot}));
    const ids=id=>!!panel.querySelector('#'+id);
    return {effects,
     eq:{canvas:ids('native-input-0-fx-0-eqCanvas'),enabled:ids('native-input-0-fx-0-native-eq-enabled'),reset:ids('native-input-0-fx-0-native-eq-reset'),preset:ids('native-input-0-fx-0-sel_eq'),gain:ids('native-input-0-fx-0-eqP1Gain'),band:ids('native-input-0-fx-0-native-eq-band'),loopCanvasStill:!!document.getElementById('eqCanvas')},
     comp:{canvas:ids('native-input-0-fx-1-compCurveCanvas'),preset:ids('native-input-0-fx-1-sel_compressor'),enabled:ids('native-input-0-fx-1-native-compressor-enabled'),threshold:ids('native-input-0-fx-1-compressorThreshold'),loopStill:!!document.getElementById('compressorThreshold')},
     delay:{preset:ids('native-input-0-fx-2-sel_delay'),sync:ids('native-input-0-fx-2-delaySync'),time:ids('native-input-0-fx-2-delayTime'),enabled:ids('native-input-0-fx-2-native-delay-enabled'),loopStill:!!document.getElementById('delayTime')},
     drive:{preset:ids('native-input-0-fx-3-sel_distortion'),amount:ids('native-input-0-fx-3-distortionAmount'),enabled:ids('native-input-0-fx-3-native-distortion-enabled'),loopStill:!!document.getElementById('distortionAmount')}};})()`);
   assert(reused.effects.every(effect=>effect.module==='input'&&effect.moduleKey===effect.key)&&reused.effects.map(effect=>effect.key).join(',')==='eq,compressor,delay,drive',JSON.stringify(reused.effects));
   assert(reused.eq.canvas&&reused.eq.enabled&&reused.eq.reset&&reused.eq.preset&&reused.eq.gain&&reused.eq.band&&reused.eq.loopCanvasStill,'input EQ reuses regular EQ controls/graph with unique prefixed IDs');
   assert(reused.comp.canvas&&reused.comp.preset&&reused.comp.enabled&&reused.comp.threshold&&reused.comp.loopStill,'input Compressor reuses regular controls and curve canvas');
   assert(reused.delay.preset&&reused.delay.sync&&reused.delay.time&&reused.delay.enabled&&reused.delay.loopStill,'input Delay reuses regular controls/presets');
   assert(reused.drive.preset&&reused.drive.amount&&reused.drive.enabled&&reused.drive.loopStill,'input Drive reuses regular distortion controls/presets');
   const placementA11y=await evaluate(`[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')].map(w=>{const label=w.querySelector('.input-fx-placement-header > span'),status=w.querySelector('.input-fx-placement-state');return {slot:Number(w.dataset.inputSlot),name:w.getAttribute('aria-label'),header:label?.textContent,state:status?.textContent,stateLabel:status?.getAttribute('aria-label'),role:status?.getAttribute('role'),live:status?.getAttribute('aria-live')};})`);
   assert.deepEqual(placementA11y.map(item=>item.name),['Input 0 FX placement 1 EQ (Q)','Input 0 FX placement 2 Compressor (C)','Input 0 FX placement 3 Delay (D)','Input 0 FX placement 4 Distortion (T)'],'actual WebView2 placement sections keep accessible names matching their visible headers: '+JSON.stringify(placementA11y));
   assert.deepEqual(placementA11y.map(item=>item.header),['FX 1 · EQ (Q)','FX 2 · Compressor (C)','FX 3 · Delay (D)','FX 4 · Distortion (T)'],'visible placement headers remain unchanged: '+JSON.stringify(placementA11y.map(item=>item.header)));
   assert(placementA11y.every((item,index)=>item.state&&item.role==='status'&&item.live==='polite'&&item.stateLabel===`Input 0 FX placement ${index+1} ${item.state}`),'actual WebView2 placement status spans are polite labelled status regions: '+JSON.stringify(placementA11y));
   const nestedControlA11y=await evaluate(`(()=>{const placements=[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')];const q=(slot,sel)=>document.querySelector('#native-input-0-fx-'+slot+'-'+sel)?.getAttribute('aria-label')??null;return {enabled:placements.map(w=>w.querySelector('input[id$="-enabled"]')?.getAttribute('aria-label')),preset:placements.map(w=>w.querySelector('select.effect-preset-select[aria-label$=" preset"]')?.getAttribute('aria-label')),reset:q(0,'native-eq-reset'),band:q(0,'native-eq-band'),canvas:q(0,'eqCanvas'),compCurve:q(1,'compCurveCanvas'),delaySync:q(2,'delaySync'),visibleLabels:placements.map(w=>w.querySelector('.module-header label')?.textContent.trim()),loopEnabled:document.getElementById('native-eq-enabled')?.getAttribute('aria-label')??null,loopPreset:document.getElementById('sel_eq')?.getAttribute('aria-label')??null};})()`);
   assert.deepEqual(nestedControlA11y.enabled,['Input 0 FX placement 1 EQ enabled','Input 0 FX placement 2 Compressor enabled','Input 0 FX placement 3 Delay enabled','Input 0 FX placement 4 Distortion enabled'],'actual WebView2 input placement enabled checkboxes have placement-specific accessible names');
   assert.deepEqual(nestedControlA11y.preset,['Input 0 FX placement 1 EQ preset','Input 0 FX placement 2 Compressor preset','Input 0 FX placement 3 Delay preset','Input 0 FX placement 4 Distortion preset'],'actual WebView2 input placement preset selectors have placement-specific accessible names');
   assert.equal(nestedControlA11y.reset,'Input 0 FX placement 1 EQ RESET','input EQ reset keeps visible text with placement context');
   assert.equal(nestedControlA11y.band,'Input 0 FX placement 1 EQ point','input EQ band selector keeps descriptive label with placement context');
   assert.equal(nestedControlA11y.canvas,'Input 0 FX placement 1 EQ curve: click a point, drag frequency and gain; horizontal handles edit bandwidth. Arrow keys move selected point, brackets change Q.','input EQ canvas keeps existing instructions with placement context');
   assert.equal(nestedControlA11y.compCurve,'Input 0 FX placement 2 Compressor input-output display curve','input Compressor canvas keeps descriptive label with placement context');
   assert.equal(nestedControlA11y.delaySync,'Input 0 FX placement 3 Delay Sync to Tempo','input Delay sync checkbox keeps visible label with placement context');
   assert.deepEqual(nestedControlA11y.visibleLabels,['eQ','Comp','Dly','distortion'],'actual WebView2 visible effect toggle labels remain unchanged');
   assert.equal(nestedControlA11y.loopEnabled,null,'loop-track EQ enabled checkbox keeps its original markup without placement aria-label');
   assert.equal(nestedControlA11y.loopPreset,'EQ Preset','loop-track EQ preset selector keeps its original aria-label');
   await evaluate(`document.querySelectorAll('.main-tab-btn')[0].click()`);
   await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
   await waitFor(`document.querySelector('#native-input-0-fx-0-native-eq-enabled')?.getBoundingClientRect().height>0`,'input EQ visible');
   await call('Emulation.setDeviceMetricsOverride',{width:1200,height:1000,deviceScaleFactor:1,mobile:false});
   await delay(200);
   // Input EQ interactive graph and band editing through real WebView2 pointer events.
   assert((await nativeRequest({operation:'mixer',action:'fx',inputId:0,slot:0,backend:'native:eq',expectedBackend:'native:eq',enabled:true,parameters:{p1Freq:1000,p1Gain:0,p1Q:.707}})).ok,'input EQ fixture accepted');
   await waitFor(`(()=>{const g=document.querySelector('#native-input-0-fx-0-eqP1Gain');const p=document.getElementById('native-input-0-fx-0-native-eq-point');return !!g&&Number(g.value)===0&&!!p&&p.textContent.includes('/ 0.0 dB /');})()`,'input EQ fixture reflected in shared panel');
   await waitFor(`(()=>{const c=document.getElementById('native-input-0-fx-0-eqCanvas');if(!c||c.getBoundingClientRect().height===0)return false;const d=c.getContext('2d').getImageData(0,0,c.width,c.height).data;let colored=0;for(let i=0;i<d.length;i+=4)if(d[i+1]>180||d[i+2]>180)colored++;return colored>200;})()`,'input EQ native response curve drawn');
   const curve0=await evaluate(`AionNative.request({operation:'equalizer',action:'curve',inputId:0,slot:0})`);
   assert(curve0.ok&&curve0.points.length===256&&curve0.ranges.length===6&&curve0.maximum>0,'native input EQ curve RPC shares the regular graph data');
   await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-0-eqCanvas');const sticky=document.querySelector('.sticky-top');c.style.scrollMarginTop=(Math.ceil(sticky?.getBoundingClientRect().height||0)+16)+'px';c.scrollIntoView({block:'start',behavior:'instant'});})()`);
   await delay(150);
   const graphRect=await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-0-eqCanvas');const r=c.getBoundingClientRect();return {left:r.left,top:r.top,width:r.width,height:r.height,visible:r.top>=0&&r.bottom<=innerHeight};})()`);
   assert(graphRect.visible&&graphRect.width>100&&graphRect.height>60,'input EQ graph is visible for pointer editing: '+JSON.stringify(graphRect));
   await evaluate(`(()=>{const s=document.getElementById('native-input-0-fx-0-native-eq-band');s.value='2';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   const xFor=frequency=>graphRect.left+Math.log(frequency/10)/Math.log(curve0.maximum/10)*graphRect.width;
   const yFor=gain=>graphRect.top+(24-gain)/48*graphRect.height;
   const beforeEq=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const beforeSlot0=beforeEq.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0);
   const beforeLoopEq=JSON.stringify(beforeEq.tracks[0].equalizer);
   const drag=async(x1,y1,x2,y2)=>{
    await call('Input.dispatchMouseEvent',{type:'mousePressed',x:x1,y:y1,button:'left',clickCount:1});
    await delay(50);
    await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:x2,y:y2,button:'left',buttons:1});
    await delay(50);
    await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:x2,y:y2,button:'left',clickCount:1});
    await delay(120);
   };
   await drag(xFor(beforeSlot0.parameters.p1Freq),yFor(beforeSlot0.parameters.p1Gain),xFor(beforeSlot0.parameters.p1Freq)+50,yFor(beforeSlot0.parameters.p1Gain)-35);
   let graphState=null;
   for(let n=0;n<120;++n){
    graphState=await evaluate(`AionNative.request({operation:'snapshot'})`);
    const fx=graphState.mixer.inputs[0].fxSlots.find(item=>item.slot===0);
    if(fx&&fx.parameters.p1Freq!==beforeSlot0.parameters.p1Freq&&fx.parameters.p1Gain!==beforeSlot0.parameters.p1Gain)break;
    await delay(50);
   }
   const graphSlot0=graphState.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0);
   assert(graphSlot0.parameters.p1Freq!==beforeSlot0.parameters.p1Freq&&graphSlot0.parameters.p1Gain!==beforeSlot0.parameters.p1Gain,'input EQ canvas drag edits the selected input band in native state');
   assert.equal(JSON.stringify(graphState.tracks[0].equalizer),beforeLoopEq,'input EQ graph edits leave loop track EQ isolated');
   // Bandwidth handle drag edits Q through the shared graph interaction.
   let curve1=null;
   for(let n=0;n<80;++n){curve1=await evaluate(`AionNative.request({operation:'equalizer',action:'curve',inputId:0,slot:0})`);if(curve1.ok&&curve1.ranges?.[0])break;await delay(50);}
   assert(curve1.ok,'updated input EQ curve available');
   await waitFor(`document.getElementById('native-input-0-fx-0-native-eq-point')?.textContent.includes('/ ${graphSlot0.parameters.p1Gain.toFixed(1)} dB /')`,'input EQ drag reflected in shared panel');
   await delay(350);
   const graphRect2=await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-0-eqCanvas');const r=c.getBoundingClientRect();return {left:r.left,top:r.top,width:r.width,height:r.height,visible:r.top>=0&&r.bottom<=innerHeight};})()`);
   assert(graphRect2.visible&&graphRect2.width>100&&graphRect2.height>60,'updated input EQ graph remains visible for handle editing: '+JSON.stringify(graphRect2));
   const edgeFreq=curve1.ranges[0][1];
   const handleX=graphRect2.left+Math.log(edgeFreq/10)/Math.log(curve1.maximum/10)*graphRect2.width;
   const handleY=graphRect2.top+(24-graphSlot0.parameters.p1Gain)/48*graphRect2.height;
   const handleProbe=await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-0-eqCanvas');const hit=document.elementFromPoint(${handleX},${handleY});return {hit:hit?.tagName+'#'+(hit?.id||''),band:document.getElementById('native-input-0-fx-0-native-eq-band')?.value,readout:document.getElementById('native-input-0-fx-0-native-eq-point')?.textContent||''};})()`);
   await drag(handleX,handleY,handleX+45,handleY);
   let bandState=null;
   for(let n=0;n<120;++n){
    bandState=await evaluate(`AionNative.request({operation:'snapshot'})`);
    const fx=bandState.mixer.inputs[0].fxSlots.find(item=>item.slot===0);
    if(fx&&fx.parameters.p1Q!==graphSlot0.parameters.p1Q)break;
    await delay(50);
   }
   const bandSlot0=bandState.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0);
   assert(bandSlot0.parameters.p1Q!==graphSlot0.parameters.p1Q,'input EQ bandwidth handle drag updates native Q: '+JSON.stringify({handleX,handleY,edgeFreq,maximum:curve1.maximum,p1Gain:graphSlot0.parameters.p1Gain,p1Q:graphSlot0.parameters.p1Q,afterQ:bandSlot0.parameters.p1Q,graphRect2,handleProbe}));
   assert.equal(JSON.stringify(bandState.tracks[0].equalizer),beforeLoopEq,'input EQ bandwidth edit leaves loop track EQ isolated');
   await call('Emulation.clearDeviceMetricsOverride');
   await delay(200);
   // Regular effect presets/parameters on input placements, isolated from loop track FX.
   await waitFor(`document.querySelector('#native-input-0-fx-1-native-compressor-enabled')?.disabled===false`,'input Compressor ready');
   await editElement('#native-input-0-fx-1-sel_compressor','drums');
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return fx?.backend==='native:compressor'&&fx.preset==='drums'&&document.getElementById('native-input-0-fx-1-state')?.textContent.includes('drums');})()` ,'input Compressor preset applied');
   await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-1-compressorThreshold');c.focus();c.value='-23';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return fx?.parameters?.threshold===-23&&fx.preset===''&&!document.getElementById('native-input-0-fx-1-state')?.textContent.includes('drums');})()` ,'input Compressor parameter edit');
   await waitFor(`(()=>{const c=document.getElementById('native-input-0-fx-1-compCurveCanvas');if(!c)return false;const d=c.getContext('2d').getImageData(0,0,c.width,c.height).data;let n=0;for(let i=0;i<d.length;i+=4)if(d[i+1]>180)n++;return n>40;})()`,'input Compressor curve drawn');
   await waitFor(`document.querySelector('#native-input-0-fx-2-native-delay-enabled')?.disabled===false`,'input Delay ready');
   await editElement('#native-input-0-fx-2-sel_delay','dub');
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.backend==='native:delay'&&fx.preset==='dub';})()` ,'input Delay preset applied');
   await evaluate(`(()=>{const s=document.getElementById('native-input-0-fx-2-delaySync');s.focus();s.checked=true;s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.parameters?.sync===1;})()` ,'input Delay sync edit');
   await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-2-delayTime');c.focus();c.value='0.25';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.parameters?.time===0.25;})()` ,'input Delay time edit');
   await waitFor(`document.querySelector('#native-input-0-fx-3-native-distortion-enabled')?.disabled===false`,'input Drive schema ready');
   await waitFor(`document.querySelector('#native-input-0-fx-3-distortionAmount')?.getAttribute('aria-label')==='Input 0 FX placement 4 Distortion Amount'`,'input Drive slider accessible name');
   await editElement('#native-input-0-fx-3-sel_distortion','tube-warmth');
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===3);return fx?.backend==='native:drive'&&fx.preset==='tube-warmth';})()` ,'input Drive preset applied');
   await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-3-distortionAmount');c.focus();c.value='72';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===3);return fx?.parameters?.amount===72;})()` ,'input Drive amount edit');
   // Duplicate placements: BBKK creates two independent Reverb and two independent Dusk panels.
   await editElement('#native-input-fx-chain','BBKK');
   await evaluate(`document.getElementById('native-input-fx-chain').blur()`);
   await waitFor(`document.getElementById('native-input-fx-chain').value==='BBKK'`,'input chain field BBKK');
   await waitFor(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===4&&[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')].map(w=>w.dataset.effect).join(',')==='reverb,reverb,dusk,dusk'`,'duplicate shared input panels');
   const duplicateDom=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-panels');return {
    reverbPanels:[...p.querySelectorAll('.input-fx-placement[data-effect="reverb"]')].map(w=>({slot:w.dataset.inputSlot,id:w.querySelector('.retro-module')?.id,engine:!!w.querySelector('select[id$="sel_reverb_engine"]'),volume:!!w.querySelector('input[id$="reverbVolume"]'),reset:!!w.querySelector('button[id$="native-reverb-reset"]')})),
    duskPanels:[...p.querySelectorAll('.input-fx-placement[data-effect="dusk"]')].map(w=>({slot:w.dataset.inputSlot,id:w.querySelector('.retro-module')?.id,enabled:!!w.querySelector('input[id$="native-dusk-enabled"]'),time:!!w.querySelector('input[id$="duskTime"]'),preset:!!w.querySelector('select[id$="sel_dusk"]')})),
    placementNames:[...p.querySelectorAll('.input-fx-placement')].map(w=>w.getAttribute('aria-label')),
    nestedControls:[...p.querySelectorAll('.input-fx-placement')].map(w=>{const m=w.querySelector('.input-fx-panel-mount .retro-module');const clear=w.querySelector('[data-input-fx-clear]');return {slot:Number(w.dataset.inputSlot),enabled:w.querySelector('input[id$="-enabled"]')?.getAttribute('aria-label'),preset:w.querySelector('select.effect-preset-select[aria-label$=" preset"]')?.getAttribute('aria-label'),clear:clear?.getAttribute('aria-label'),labels:m?[...m.querySelectorAll('input,select,button,canvas')].map(e=>e.getAttribute('aria-label')):[]};}),
    idsUnique:new Set([...p.querySelectorAll('[id]')].map(e=>e.id)).size===[...p.querySelectorAll('[id]')].length};})()`);
   assert(duplicateDom.reverbPanels.length===2&&duplicateDom.reverbPanels.every((item,index)=>item.slot===String(index)&&item.id===`native-input-0-fx-${index}-native-reverb-panel`&&item.engine&&item.volume&&item.reset),'duplicate input Reverb placements own independent regular panels: '+JSON.stringify(duplicateDom.reverbPanels));
   assert(duplicateDom.duskPanels.length===2&&duplicateDom.duskPanels.every((item,index)=>item.slot===String(index+2)&&item.id===`native-input-0-fx-${index+2}-native-dusk-panel`&&item.enabled&&item.time&&item.preset),'duplicate input Dusk placements own independent regular panels: '+JSON.stringify(duplicateDom.duskPanels));
   assert.deepEqual(duplicateDom.placementNames,['Input 0 FX placement 1 Reverb (B)','Input 0 FX placement 2 Reverb (B)','Input 0 FX placement 3 Dusk (K)','Input 0 FX placement 4 Dusk (K)'],'duplicate placement sections have distinct slot names matching their headers');
   assert.deepEqual(duplicateDom.nestedControls.map(item=>item.enabled),['Input 0 FX placement 1 Reverb enabled','Input 0 FX placement 2 Reverb enabled','Input 0 FX placement 3 Dusk enabled','Input 0 FX placement 4 Dusk enabled'],'duplicate Reverb/Dusk enabled checkboxes keep distinct placement names');
   assert.deepEqual(duplicateDom.nestedControls.map(item=>item.preset),['Input 0 FX placement 1 Reverb preset','Input 0 FX placement 2 Reverb preset','Input 0 FX placement 3 Dusk preset','Input 0 FX placement 4 Dusk preset'],'duplicate Reverb/Dusk preset selectors keep distinct placement names');
   assert.deepEqual(duplicateDom.nestedControls.map(item=>item.clear),['Clear input FX slot 1','Clear input FX slot 2','Clear input FX slot 3','Clear input FX slot 4'],'duplicate placement clear buttons keep slot-specific labels');
   for(const [index,item] of duplicateDom.nestedControls.entries()){
    assert(item.labels.length>0&&item.labels.every(label=>typeof label==='string'&&label.startsWith(`Input 0 FX placement ${index+1} `)),'duplicate placement controls all carry their own slot name: '+JSON.stringify(item));
   }
   assert.notDeepEqual(duplicateDom.nestedControls[0].labels,duplicateDom.nestedControls[1].labels,'duplicate Reverb placement controls stay distinguishable');
   assert.notDeepEqual(duplicateDom.nestedControls[2].labels,duplicateDom.nestedControls[3].labels,'duplicate Dusk placement controls stay distinguishable');
   assert(duplicateDom.idsUnique,'duplicate shared panels keep unique DOM IDs');
   await waitFor(`document.querySelector('#native-input-0-fx-0-sel_reverb_engine')?.disabled===true&&!document.querySelector('#native-input-0-fx-1-native-reverb-enabled')?.disabled`,'input Reverb panels ready');
   assert.equal(await evaluate(`document.querySelector('#native-input-0-fx-0-sel_reverb_engine').value`),'convolution','input Reverb fixed convolution engine control');
   await editElement('#native-input-0-fx-1-sel_reverb','hall');
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const a=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0),b=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return a?.backend==='native:reverb'&&b?.backend==='native:reverb'&&b.preset==='hall'&&!a.preset&&document.getElementById('native-input-0-fx-1-state')?.textContent.includes('hall')&&!document.getElementById('native-input-0-fx-0-state')?.textContent.includes('hall');})()` ,'duplicate input Reverb independent preset edit');
   await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-1-reverbVolume');c.focus();c.value='1.35';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const a=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0),b=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return b?.parameters?.volume===1.35&&a?.parameters?.volume!==1.35&&!document.getElementById('native-input-0-fx-1-state')?.textContent.includes('hall');})()` ,'duplicate input Reverb independent volume edit');
   await waitFor(`document.querySelector('#native-input-0-fx-2-native-dusk-enabled')?.disabled===false`,'input Dusk ready');
   await editElement('#native-input-0-fx-3-sel_dusk','ghost-choir');
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const a=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2),b=s.mixer.inputs[0].fxSlots.find(item=>item.slot===3);return a?.backend==='native:dusk'&&b?.backend==='native:dusk'&&b.preset==='ghost-choir'&&!a.preset&&document.getElementById('native-input-0-fx-3-state')?.textContent.includes('ghost-choir')&&!document.getElementById('native-input-0-fx-2-state')?.textContent.includes('ghost-choir');})()` ,'duplicate input Dusk independent preset edit');
   await evaluate(`(()=>{const c=document.getElementById('native-input-0-fx-3-duskGrainMix');c.focus();c.value='0.64';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const a=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2),b=s.mixer.inputs[0].fxSlots.find(item=>item.slot===3);return Math.abs(b?.parameters?.grainMix-0.64)<1e-9&&Math.abs(a?.parameters?.grainMix-0.2)<1e-6&&!document.getElementById('native-input-0-fx-3-state')?.textContent.includes('ghost-choir');})()` ,'duplicate input Dusk independent parameter edit');
   // Input strip full preset, chain-only preset recall, clear slot and focus/rejection guards.
   await evaluate(`(()=>{const n=document.getElementById('native-input-fx-preset-name');n.focus();n.value=${JSON.stringify(inputPresetPrefix+'Keep')};n.dispatchEvent(new Event('input',{bubbles:true}));document.getElementById('native-input-fx-preset-save').click();})()`);
   let saved=null;
   for(let n=0;n<120;++n){saved=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const p=(s.mixer?.presets||[]).find(item=>String(item.name)===${JSON.stringify(inputPresetPrefix+'Keep')});return p?{id:Number(p.id)}:null;})()`);if(saved)break;await delay(50);}
   assert(saved&&Number.isInteger(saved.id),'input full preset saved through the library UI');
   temporaryInputPreset=saved.id;
   await waitFor(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value==='${saved.id}')`,'saved full preset option');
   await editElement('#native-input-fx-preset',String(saved.id));
   await waitFor(`document.getElementById('native-input-fx-preset').value==='${saved.id}'`,'input full preset selected');
   await editElement('#native-input-fx-chain','KBBK');
   await evaluate(`document.getElementById('native-input-fx-chain').blur()`);
   await waitFor(`document.getElementById('native-input-fx-chain').value==='KBBK'&&document.getElementById('native-input-fx-preset').value===''`,'chain reorder KBBK clears full preset selection');
   await waitFor(`document.getElementById('native-input-chain-preset').options.length>1`,'input chain preset options');
   await editElement('#native-input-chain-preset','preset:'+saved.id);
   await waitFor(`document.getElementById('native-input-fx-chain').value==='BBKK'`,'chain-only preset restores order');
   const orderOnly=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert(orderOnly.mixer.inputs[0].fxSlots.find(fx=>fx.slot===3)?.parameters?.grainMix===0.64,'chain-only preset recall preserves current input settings');
   await editElement('#native-input-fx-chain','R');
   assert.equal(await evaluate(`document.getElementById('native-input-fx-chain').value`),'BBKK','focused rejected input chain restores native order');
   // Clear one duplicate slot through the regular panel wrapper; siblings remain.
   await evaluate(`document.querySelector('#native-input-fx-panels .input-fx-placement[data-input-slot="1"] [data-input-fx-clear]').click()`);
   await waitFor(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const a=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0),b=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return a?.backend==='native:reverb'&&!b;})()` ,'clear input slot through shared placement wrapper');
   // Tab scope switches preserve input/loop state and hide input panels under loop scope.
   const beforeSwitch=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.querySelector('#fx-tabs-container button:nth-child(1)').click()`);
   await waitFor(`!document.getElementById('native-input-fx-panel').getBoundingClientRect().height&&document.getElementById('eqCanvas').getBoundingClientRect().height>0`,'loop scope restored');
   await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
   await waitFor(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0&&document.getElementById('native-input-fx-panels').children.length>0`,'input scope restored');
   const afterSwitch=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.deepEqual(afterSwitch.mixer.inputs[0].fxSlots||[],beforeSwitch.mixer.inputs[0].fxSlots||[],'tab scope switches preserve input FX state');
   const finalState=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.equal(JSON.stringify(finalState.tracks.map(t=>({equalizer:t.equalizer,compressor:t.compressor,delay:t.delay,drives:t.drives,reverb:t.reverb,dusk:t.dusk}))),originalTrackFx,'input regular controls never alter loop track FX targets');
   const layoutOutput=path.resolve(__dirname,'../build/input-ui-codex');fs.mkdirSync(layoutOutput,{recursive:true});
   await evaluate(`document.getElementById('native-input-fx-panel').scrollIntoView({behavior:'instant',block:'start'})`);await delay(150);
   const sharedScreenshot=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});
   fs.writeFileSync(path.join(layoutOutput,'shared-input-effects.png'),Buffer.from(sharedScreenshot.data,'base64'));
   console.log('PASS: actual WebView2 shared regular input panels reuse controls/presets, interactive EQ graph/band editing isolates input vs loop targets and duplicate placements stay independent');
  }catch(error){
   try{console.error('Input shared panel failure state',JSON.stringify(await evaluate(`(()=>{const p=document.getElementById('native-input-fx-panels');return {chain:document.getElementById('native-input-fx-chain')?.value,links:[...document.querySelectorAll('#native-input-fx-links button[data-placed="true"]')].map(e=>e.dataset.letter).join(''),panels:p?[...p.children].map(w=>({slot:w.dataset.inputSlot,key:w.dataset.effect,html:w.textContent.slice(0,120)})):[],status:document.getElementById('native-status')?.textContent};})()`)));}catch{}
   throw error;
  }finally{
   try{
    if(temporaryInputPreset)await nativeRequest({operation:'mixer',action:'deletePreset',inputId:0,presetId:temporaryInputPreset});
    for(const preset of originalInputState.mixer?.presets||[]){
     if(!String(preset.name).startsWith(inputPresetPrefix))continue;
     await nativeRequest({operation:'mixer',action:'deletePreset',inputId:0,presetId:Number(preset.id)});
    }
    for(let slot=0;slot<11;++slot){
     const fx=originalSlots.find(item=>item.slot===slot);
     let restore={backend:'empty'};
     if(fx){
      restore={backend:fx.backend,enabled:fx.enabled};
      if(fx.preset)restore.preset=fx.preset;
      else if(fx.parameters&&fx.backend!=='empty')restore.parameters=fx.parameters;
     }
     await nativeRequest({operation:'mixer',action:'fx',inputId:0,slot,...restore});
    }
    await nativeRequest({operation:'mixer',action:'chain',inputId:0,order:originalInputState.hostedEffectChain?.order||''});
    const restored=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.deepEqual(restored.mixer.inputs[0].fxSlots||[],originalSlots,'exact original input FX slots restored after shared panel tests');
    assert(!(restored.mixer.presets||[]).some(preset=>String(preset.name).startsWith(inputPresetPrefix)||Number(preset.id)===temporaryInputPreset),'temporary input FX presets are removed after shared panel tests: '+JSON.stringify(restored.mixer.presets));
   }finally{}
  }
  console.log('PASS: actual native INPUT strip controls, loop capture DRY/WET selector, input meter and persistent unmonitored-input warning/capture indicator');
 }
 // Master Rec reuses the original project/menu button and timer; no duplicate
 // recording controls/paragraphs exist in MASTER OUTPUT/VU. Presentation
 // fixtures drive recording/chooser/save state and elapsed timing without
 // starting a real capture or opening a destination dialog in this GUI smoke.
 {
  const masterRec=await evaluate(`(()=>{
   const btn=document.getElementById('masterRecBtn'),timer=document.getElementById('masterRecTimeDisplay'),section=btn?.closest('.project-capture-section'),vu=document.getElementById('mod-master');
   return {btn:!!btn,timer:!!timer,btnInProject:!!section&&section.id!=='mod-master'&&section.contains(btn)&&section.contains(timer),inMenu:!!document.querySelector('#mod-menu #masterRecBtn')&&!!document.querySelector('#mod-menu #masterRecTimeDisplay'),btnLabel:btn?.textContent.trim(),btnClass:btn?.className,timerLabel:timer?.textContent.trim(),timerClass:timer?.className,
    vuDuplicate:!!vu&&(!!vu.querySelector('#native-record-master,#native-record-master-status,#native-rec-meter')||[...vu.querySelectorAll('button,p')].some(e=>/RECORD MASTER|STOP MASTER|REC METER/i.test(e.textContent||''))),
    disabled:btn?.disabled,textSafe:!/<|>/.test(btn?.innerHTML||'')};})()`);
  assert(masterRec.btn&&masterRec.timer&&masterRec.btnInProject&&masterRec.inMenu,JSON.stringify(masterRec));
  assert.equal(masterRec.btnLabel,'[M]ASTER REC');assert(masterRec.btnClass.includes('project-master-record'));
  assert.equal(masterRec.timerLabel,'00:00');assert(masterRec.timerClass.includes('project-record-time'));
  assert(!masterRec.vuDuplicate,'duplicate recording button/paragraphs are absent from MASTER OUTPUT/VU: '+JSON.stringify(masterRec));
  if(snapshot.audioReady)assert.equal(masterRec.disabled,false,'original master record button is active with audio');
  const fixture=async(state,seconds,status)=>{
   await evaluate(`window.masterRecFixture=${JSON.stringify({state,seconds,status})};if(!window.savedMasterRecEmit){window.savedMasterRecEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result){Object.assign(message.result,{masterRecordState:window.masterRecFixture.state,masterRecordSeconds:window.masterRecFixture.seconds,masterRecordStatus:window.masterRecFixture.status,masterRecordFrames:window.masterRecFixture.seconds>0?Math.round(window.masterRecFixture.seconds*message.result.sampleRate):0});payload=JSON.stringify(message);}return window.savedMasterRecEmit.call(this,event,payload);};}}`);
   const expectedPressed=String(['recording','starting','stopping'].includes(state)),expectedTimer=seconds===125.9?'02:05':'00:00';
   for(let n=0;n<80;++n){const observed=await evaluate(`({pressed:document.getElementById('masterRecBtn').getAttribute('aria-pressed'),timer:document.getElementById('masterRecTimeDisplay').textContent,disabled:document.getElementById('masterRecBtn').disabled,title:document.getElementById('masterRecBtn').title,status:document.getElementById('native-status').textContent})`);if(observed.pressed===expectedPressed&&observed.timer===expectedTimer)return observed;await delay(50);}assert.fail('master record presentation did not refresh');};
  const recording=await fixture('recording',125.9,'RECORDING TEST TAKE');
  assert.equal(recording.pressed,'true');assert(recording.title.includes('Stop and finalize'));assert(recording.status.includes('RECORDING TEST TAKE'));
  assert(await evaluate(`document.getElementById('masterRecBtn').textContent.trim()==='[M]ASTER REC'`),'recording retains original button label');
  assert(await evaluate(`document.getElementById('native-input-capture-indicator').textContent.includes('CAPTURE [MASTER TAKE]')&&!document.getElementById('native-input-capture-indicator').hidden`),'retained recording capture indicator follows native master state');
  const choosing=await fixture('choosing',0,'');
  assert.equal(choosing.disabled,true,'native chooser disables original button');assert(choosing.title.includes('Choose a master recording destination'));
  assert.equal(await evaluate(`!document.getElementById('native-input-capture-indicator').hidden`),false,'chooser state hides active capture indicator');
  await fixture('idle',0,'');
  if(snapshot.audioReady){
   // Reference KeyM parity through the real WebView2 keyboard path. The backend
   // invoke is intercepted only to avoid creating a real local take in the GUI
   // smoke; its synthesized completion uses the same bridge reply path as native.
   await evaluate(`window.masterKeyLog=[];window.masterEmitEvent=__JUCE__.backend.emitEvent;window.masterEmitByBackend=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitEvent=function(name,params){if(name==='__juce__invoke'&&params?.name==='aionRequest'&&params.params?.[0]?.operation==='masterRecord'){const request=params.params[0];window.masterKeyLog.push(request);window.masterEmitByBackend.call(this,'__juce__complete',JSON.stringify({promiseId:params.resultId,result:{_aionSession:request._aionSession,ok:true}}));return;}return window.masterEmitEvent.call(this,name,params);};window.masterDown=AionPerformance.prototype.down;AionPerformance.prototype.down=function(event){window.masterKeyboard=this;return window.masterDown.call(this,event);};document.activeElement?.blur();`);
   const sendM=async()=>{await call('Input.dispatchKeyEvent',{type:'keyDown',code:'KeyM',key:'m',windowsVirtualKeyCode:77});await call('Input.dispatchKeyEvent',{type:'keyUp',code:'KeyM',key:'m',windowsVirtualKeyCode:77});await delay(100);};
   // Choosing and idle share pressed=false/00:00, so wait for the idle snapshot
   // to actually arrive (button re-enabled) before exercising the key.
   for(let n=0;n<80;++n){if(await evaluate(`!document.getElementById('masterRecBtn').disabled`))break;await delay(50);}
   assert.equal(await evaluate(`document.getElementById('masterRecBtn').disabled`),false,'idle master record button is enabled before KeyM');
   await sendM();
   let masterKeys=await evaluate(`window.masterKeyLog`);
   assert.equal(masterKeys.length,1,'one M press sends exactly one master-record request: '+JSON.stringify(masterKeys));
   assert.equal(masterKeys[0].action,'start');assert.equal(masterKeys[0].local,true);assert(!('choose' in masterKeys[0]));assert.equal(typeof masterKeys[0].generation,'number');
   assert.deepEqual(await evaluate(`({pressed:document.getElementById('masterRecBtn').getAttribute('aria-pressed'),timer:document.getElementById('masterRecTimeDisplay').textContent})`),{pressed:'false',timer:'00:00'},'M start leaves idle button/timer presentation unchanged');
   await fixture('recording',125.9,'RECORDING TEST TAKE');
   await sendM();
   masterKeys=await evaluate(`window.masterKeyLog`);
   assert.equal(masterKeys.length,2,'one M press on an active take sends exactly one stop: '+JSON.stringify(masterKeys));
   assert.equal(masterKeys[1].action,'stop');assert(!('choose' in masterKeys[1]));assert(!('generation' in masterKeys[1]));
   assert.deepEqual(await evaluate(`({pressed:document.getElementById('masterRecBtn').getAttribute('aria-pressed'),timer:document.getElementById('masterRecTimeDisplay').textContent})`),{pressed:'true',timer:'02:05'},'M stop leaves recording button/timer presentation unchanged');
   await evaluate(`(()=>{const i=document.createElement('input');i.type='text';i.id='master-key-typing';document.body.append(i);i.focus();})()`);
   const beforeTyping=masterKeys.length;
   await sendM();
   assert.equal((await evaluate(`window.masterKeyLog`)).length,beforeTyping,'typing M never toggles master recording');
   await evaluate(`document.getElementById('master-key-typing').remove();document.activeElement?.blur()`);
   await evaluate(`(()=>{const k=window.masterKeyboard;window.masterAction=k.actions.action;k.actions.action=()=>{};k.press(0,'Digit1');})()`);
   const beforeHeld=beforeTyping;
   await sendM();
   assert.equal((await evaluate(`window.masterKeyLog`)).length,beforeHeld,'M is ignored while a loop gesture is selected');
   await evaluate(`(()=>{const k=window.masterKeyboard;k.release('Digit1');k.actions.action=window.masterAction;delete window.masterAction;})()`);
   await sendM();
   assert.equal((await evaluate(`window.masterKeyLog`)).length,beforeHeld+1,'M resumes after the loop gesture releases');
   await evaluate(`__JUCE__.backend.emitEvent=window.masterEmitEvent;AionPerformance.prototype.down=window.masterDown;delete window.masterEmitEvent;delete window.masterEmitByBackend;delete window.masterDown;delete window.masterKeyboard;delete window.masterKeyLog;`);
  }
  await evaluate(`if(window.savedMasterRecEmit){__JUCE__.backend.emitByBackend=window.savedMasterRecEmit;delete window.savedMasterRecEmit;}delete window.masterRecFixture;`);
  for(let n=0;n<80;++n){if(await evaluate(`document.getElementById('masterRecBtn').getAttribute('aria-pressed')==='false'`))break;await delay(50);}
  assert.equal(await evaluate(`document.getElementById('masterRecBtn').getAttribute('aria-pressed')`),'false','idle restore clears pressed state');
  console.log('PASS: Master Rec reuses original project/menu button and timer, removes VU duplicates and starts immediately in local take storage without a pre-capture picker');
 }
 // LIVE master mixer retains original master + InputId 0 strips and routes
 // through existing masterGain and InputMixer owners; unported strips stay out.
 {
  const beforeLive=await evaluate(`AionNative.request({operation:'snapshot'})`);
  await evaluate(`document.querySelectorAll('.main-tab-btn')[3].click()`);
  assert(await evaluate(`document.getElementById('ws-live').classList.contains('active')`));
  const live=await evaluate(`(()=>{const el=id=>document.getElementById(id);return {
   present:['live_mm_slider_master_vol','live_mm_vu_master','live_mm_master_v','live_mm_slider_in_0','live_mm_mute_in_0','live_mm_vu_in_0','live_mm_in_v_0'].every(id=>!!el(id)),
   masterDisabled:el('live_mm_slider_master_vol').disabled,inputDisabled:el('live_mm_slider_in_0').disabled,
   inputLabel:el('live_mm_slider_in_0').closest('.live-mixer-fader').parentElement.querySelector('label').textContent,
   muteTitle:el('live_mm_mute_in_0').title,
   masterMeterDisabled:el('live_mm_vu_master').getAttribute('aria-disabled'),
   masterMeterRole:el('live_mm_vu_master').getAttribute('role'),
   masterMeterText:el('live_mm_vu_master').getAttribute('aria-valuetext'),
   masterMeterTitle:el('live_mm_vu_master').title,
   masterMeterLabel:el('live_mm_vu_master').getAttribute('aria-label'),
   inputMeterDisabled:el('live_mm_vu_in_0').getAttribute('aria-disabled'),
   handlers:[...document.querySelectorAll('#live-mastermix-container *')].flatMap(e=>[...e.attributes].filter(a=>/^on/i.test(a.name))).length,
   drones:document.querySelectorAll('#live-mastermix-container input[type=range][id^=live_mm_slider_d_]').length,
   samplers:document.querySelectorAll('#live-mastermix-container input[type=range][id^=live_mm_slider_s_]').length,
   droneMetersUnavailable:[...document.querySelectorAll('#live-mastermix-container [id^=live_mm_vu_d_]')].every(e=>e.getAttribute('aria-disabled')==='true'),
   samplerMetersUnavailable:[...document.querySelectorAll('#live-mastermix-container [id^=live_mm_vu_s_]')].every(e=>e.getAttribute('aria-disabled')==='true'),
   droneSolosEnabled:[...document.querySelectorAll('#live-mastermix-container [id^=live_mm_solo_d_]')].every(e=>e.disabled===${!beforeLive.audioReady}&&e.getAttribute('aria-pressed')==='false'),
   droneSoloControls:[...document.querySelectorAll('#drone-instances-container [data-drone-solo]')].every(e=>e.disabled===${!beforeLive.audioReady}&&e.getAttribute('aria-pressed')==='false'),
   liveDrones:document.querySelectorAll('#live-drones-container > .synth-instance-wrapper').length,
   liveSamplers:document.querySelectorAll('#live-samplers-container > .synth-instance-wrapper').length};})()`);
  assert(live.present&&live.masterMeterDisabled===null&&live.inputMeterDisabled===null&&live.handlers===0&&live.inputLabel==='INPUT 0'&&live.muteTitle.includes('mute')&&live.drones===beforeLive.drones.length&&live.samplers===beforeLive.samplers.length&&live.liveDrones===beforeLive.drones.length&&live.liveSamplers===beforeLive.samplers.length&&live.droneMetersUnavailable&&live.samplerMetersUnavailable&&live.droneSolosEnabled&&live.droneSoloControls,JSON.stringify(live));
  assert(live.masterMeterRole==='meter'&&typeof live.masterMeterText==='string'&&/^(CLIP|.* dBFS)$/.test(live.masterMeterText),'LIVE master meter is active with a live native reading: '+JSON.stringify({role:live.masterMeterRole,text:live.masterMeterText}));
  assert(live.masterMeterTitle.includes('pre-limiter')&&live.masterMeterTitle.includes('M-tap')&&live.masterMeterTitle.includes('performed'),'LIVE master meter describes the pre-limiter performed-mix reading: '+live.masterMeterTitle);
  assert.equal(live.masterMeterLabel,'Master pre-limiter performed mix level','LIVE master meter exposes its performed-mix aria-label');
   if(beforeLive.audioReady){
    assert(await evaluate(`!document.getElementById('live_mm_solo_d_0').disabled`),'LIVE drone solo is enabled with audio readiness');
    await evaluate(`document.getElementById('live_mm_solo_d_0').click()`);
    let liveDroneSoloOn=null;
    for(let n=0;n<80;++n){liveDroneSoloOn=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {id:s.droneSoloId,solo:s.drones[0].solo,live:document.getElementById('live_mm_solo_d_0').getAttribute('aria-pressed'),rack:document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]')?.getAttribute('aria-pressed')};})()`);if(liveDroneSoloOn.id===0&&liveDroneSoloOn.solo&&liveDroneSoloOn.live==='true'&&liveDroneSoloOn.rack==='true')break;await delay(50);}
    assert(liveDroneSoloOn.id===0&&liveDroneSoloOn.solo&&liveDroneSoloOn.live==='true'&&liveDroneSoloOn.rack==='true','LIVE drone S dispatches shared solo and mirrors aria-pressed in both controls');
    await evaluate(`document.getElementById('live_mm_solo_d_0').click()`);
    let liveDroneSoloOff=null;
    for(let n=0;n<80;++n){liveDroneSoloOff=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {id:s.droneSoloId,solo:s.drones[0].solo,live:document.getElementById('live_mm_solo_d_0').getAttribute('aria-pressed'),rack:document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]')?.getAttribute('aria-pressed')};})()`);if(liveDroneSoloOff.id===-1&&!liveDroneSoloOff.solo&&liveDroneSoloOff.live==='false'&&liveDroneSoloOff.rack==='false')break;await delay(50);}
    assert(liveDroneSoloOff.id===-1&&!liveDroneSoloOff.solo&&liveDroneSoloOff.live==='false'&&liveDroneSoloOff.rack==='false','LIVE drone S repeat releases solo in both controls');
   }
  if(snapshot.audioReady){
   assert(!live.masterDisabled&&!live.inputDisabled,'LIVE master/input strips are active with audio');
   const originalMaster=Number(beforeLive.masterGain);
   await evaluate(`(()=>{const s=document.getElementById('live_mm_slider_master_vol');s.value='0.42';s.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   let liveState;
   for(let n=0;n<60;++n){liveState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(liveState.masterGain-0.42)<1e-6&&Math.abs(Number(await evaluate(`document.getElementById('native-master').value`))-0.42)<1e-6)break;await delay(50);}
   assert(Math.abs(liveState.masterGain-0.42)<1e-6,'LIVE master strip reaches existing masterGain');
   const mirroredMaster=Number(await evaluate(`document.getElementById('native-master').value`));
   assert(Math.abs(mirroredMaster-0.42)<1e-6&&Math.abs(mirroredMaster-Number(liveState.masterGain))<1e-6,'LIVE master and main MASTER slider mirror one parameter');
   assert((await evaluate(`AionNative.request({operation:'setParameter',id:'masterGain',value:${originalMaster}})`)).ok,'restore masterGain');
   for(let n=0;n<60;++n){liveState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(liveState.masterGain-originalMaster)<1e-6)break;await delay(50);}
   const originalFader=Number(liveState.mixer.inputs[0].fader);
   await evaluate(`(()=>{const s=document.getElementById('live_mm_slider_in_0');s.value='0.37';s.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   for(let n=0;n<60;++n){liveState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(liveState.mixer.inputs[0].fader-0.37)<0.001)break;await delay(50);}
   assert(Math.abs(liveState.mixer.inputs[0].fader-0.37)<0.001,'LIVE input strip fader reaches existing InputMixer route');
   assert((await evaluate(`AionNative.request(${JSON.stringify({operation:'mixer',action:'set',inputId:0,generation:beforeLive.generation,fader:originalFader})})`)).ok,'restore input fader');
   for(let n=0;n<60;++n){liveState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(liveState.mixer.inputs[0].fader-originalFader)<0.001)break;await delay(50);}
   const originalMute=!!liveState.mixer.inputs[0].mute;
   await evaluate(`document.getElementById('live_mm_mute_in_0').click()`);
   for(let n=0;n<60;++n){liveState=await evaluate(`AionNative.request({operation:'snapshot'})`);const pressed=await evaluate(`document.getElementById('live_mm_mute_in_0').getAttribute('aria-pressed')`);if(!!liveState.mixer.inputs[0].mute===!originalMute&&pressed===String(!originalMute))break;await delay(50);}
   assert(!!liveState.mixer.inputs[0].mute===!originalMute,'LIVE input M button reaches performed-mix mute');
   assert.equal(await evaluate(`document.getElementById('live_mm_mute_in_0').getAttribute('aria-pressed')`),String(!originalMute),'LIVE input mute reflects accepted state');
   await evaluate(`document.getElementById('live_mm_mute_in_0').click()`);
   for(let n=0;n<60;++n){liveState=await evaluate(`AionNative.request({operation:'snapshot'})`);const pressed=await evaluate(`document.getElementById('live_mm_mute_in_0').getAttribute('aria-pressed')`);if(!!liveState.mixer.inputs[0].mute===originalMute&&pressed===String(originalMute))break;await delay(50);}
   assert(!!liveState.mixer.inputs[0].mute===originalMute,'LIVE input mute restores');
   const liveMeter=await evaluate(`(()=>{const m=document.getElementById('live_mm_vu_in_0');return {title:m.title,label:m.getAttribute('aria-label'),text:m.getAttribute('aria-valuetext')};})()`);
   assert(liveMeter.title.includes('input post-FX/fader/pan')&&liveMeter.title.includes('before mute/solo'),'LIVE input meter keeps its input capture description after refresh: '+liveMeter.title);
   assert.equal(liveMeter.label,'Input 0 capture level','LIVE input meter exposes its input capture aria-label');
   assert.equal(typeof liveMeter.text,'string','LIVE input meter presents native RMS/held-peak reading');
   const liveMasterMeter=await evaluate(`(()=>{const m=document.getElementById('live_mm_vu_master');return {title:m.title,label:m.getAttribute('aria-label'),text:m.getAttribute('aria-valuetext'),role:m.getAttribute('role'),disabled:m.getAttribute('aria-disabled')};})()`);
   assert.equal(liveMasterMeter.disabled,null,'LIVE master meter is not aria-disabled after live refresh');
   assert.equal(liveMasterMeter.role,'meter','LIVE master meter exposes the shared meter role after live refresh');
   assert(liveMasterMeter.title.includes('pre-limiter')&&liveMasterMeter.title.includes('M-tap')&&liveMasterMeter.title.includes('performed'),'LIVE master meter keeps its pre-limiter performed-mix description after refresh: '+liveMasterMeter.title);
   assert.equal(liveMasterMeter.label,'Master pre-limiter performed mix level','LIVE master meter keeps its performed-mix aria-label after refresh');
   assert(typeof liveMasterMeter.text==='string'&&/^(CLIP|.* dBFS)$/.test(liveMasterMeter.text),'LIVE master meter exposes its live native aria-valuetext: '+liveMasterMeter.text);
  }
  await evaluate(`document.querySelectorAll('.main-tab-btn')[0].click()`);
  assert(await evaluate(`document.getElementById('ws-loops').classList.contains('active')`));
  console.log('PASS: LIVE master + InputId 0 strips reuse original markup, masterGain and InputMixer routing');
 }
 // Reference sampler pads: preserved markup/IDs, native handlers only, and
 // every edit reaches the one native sampler owner through the shared request.
 // Snapshot reconciliation covers load/clear/stopAll/one-shot and keeps the
 // unrelated loop clip identities and history untouched.
 {
  const pads=await evaluate(`(()=>{const list=[...document.querySelectorAll('#samplers-content .sampler-track')];return {
   count:list.length,ids:list.map(e=>e.id),
   handlers:[...document.querySelectorAll('#samplers-content *')].flatMap(e=>[...e.attributes].filter(a=>/^on/i.test(a.name))).length,
   playDisabled:document.querySelector('[data-sampler-action="0"]').disabled,
   vuDisabled:document.getElementById('sampler-vu-0').getAttribute('aria-disabled'),
   transforms:[...document.querySelectorAll('#samplers-content .sampler-transform-button')].map(b=>({kind:b.dataset.samplerReverse!==undefined?'reverse':b.dataset.samplerNormalize!==undefined?'normalize':'unknown',disabled:b.disabled,title:b.title}))};})()`);
  assert.equal(pads.count,10,'All ten reference sampler pads are rendered: '+JSON.stringify(pads));
  assert.deepEqual(pads.ids,Array.from({length:10},(_,i)=>`sampler-track-${i}`),'Pads keep the reference IDs and order');
  assert.equal(pads.handlers,0,'Sampler pads use native handlers only');
  assert(pads.playDisabled&&pads.vuDisabled==='true','Empty pads disable playback and declare the missing meter');
  assert(pads.transforms.length===20&&pads.transforms.every(t=>t.disabled&&t.kind!=='unknown'&&!t.title),
    'Empty pads disable both native transform buttons truthfully: '+JSON.stringify(pads.transforms.slice(0,4)));
  const samplerSnapshot=async()=>await evaluate(`AionNative.request({operation:'snapshot'})`);
  const waitSampler=async(predicate,label)=>{for(let n=0;n<160;++n){const value=await samplerSnapshot();if(predicate(value))return value;await delay(50);}assert.fail('Timed out: '+label);};
  const padDom=async id=>await evaluate(`(()=>{const root=document.getElementById('sampler-track-${id}');if(!root)return null;const canvas=document.getElementById('samp-wave-${id}');let drawn=0;if(canvas){const d=canvas.getContext('2d').getImageData(0,0,canvas.width,canvas.height).data;for(let i=3;i<d.length;i+=4)if(d[i])drawn++;}const q=s=>root.querySelector(s);return {
   state:root.dataset.state,
   status:q('[data-sampler-status]')?.textContent,
   action:q('[data-sampler-action]')?.textContent,
   actionDisabled:q('[data-sampler-action]')?.disabled,
   actionPressed:q('[data-sampler-action]')?.getAttribute('aria-pressed'),
   mute:q('[data-sampler-mute]')?.textContent,
   mutePressed:q('[data-sampler-mute]')?.getAttribute('aria-pressed'),
   muteActive:q('[data-sampler-mute]')?.classList.contains('is-active'),
   soloPressed:q('[data-sampler-solo]')?.getAttribute('aria-pressed'),
   soloActive:q('[data-sampler-solo]')?.classList.contains('is-active'),
   loopPressed:q('[data-sampler-loop]')?.getAttribute('aria-pressed'),
   loopActive:q('[data-sampler-loop]')?.classList.contains('is-active'),
   loopDisabled:q('[data-sampler-loop]')?.disabled,
   reverseDisabled:q('[data-sampler-reverse]')?.disabled,
   normalizeDisabled:q('[data-sampler-normalize]')?.disabled,
   badgeHidden:q('[data-sampler-loop-badge]')?.hidden,
   duration:q('[data-sampler-duration]')?.textContent,
   name:q('[data-sampler-name]')?.value,
   volume:document.getElementById('samp_vol_${id}')?.textContent,
   pan:document.getElementById('samp_pan_${id}')?.textContent,
   speed:document.getElementById('samp_spd_${id}')?.textContent,
   drawn};})()`);
  const waitPad=async(id,predicate,label)=>{for(let n=0;n<160;++n){const value=await padDom(id);if(predicate(value))return value;await delay(50);}assert.fail('Timed out: '+label+' '+JSON.stringify(await padDom(id)));};
  const initial=await samplerSnapshot();
  const original0=initial.samplers[0];
  assert(initial.audioReady&&Number.isFinite(initial.sampleRate)&&initial.sampleRate>0,'Sampler UI native audio ready');
  assert(initial.samplers.every(s=>s.signalChain===defaultSamplerChain&&s.chain?.order===defaultSamplerChain),'New samplers carry the derived regular loop default FX chain');
  assert(initial.samplers.every(s=>!s.chain.reverse&&!s.chain.equalizer.enabled&&!s.chain.compressor.enabled&&!s.chain.delay.enabled&&!s.chain.reverb.enabled&&!s.chain.dusk.enabled&&!s.chain.zigZ.enabled&&!s.chain.griz.enabled&&s.chain.drives.every(d=>!d.enabled)),'Default sampler chains start neutral with every effect bypassed');
  let initialSamplerFxDom=null;
  for(let n=0;n<80;++n){
    initialSamplerFxDom=await evaluate(`(()=>{const root=document.getElementById('sampler-track-0');if(!root)return null;const q=s=>root.querySelector(s);const links=q('[data-sampler-fx-links="0"]');const rows=[...(links?.children||[])];return {chain:q('[data-sampler-chain="0"]')?.value,letters:rows.map(h=>h.querySelector('input')?.dataset?.samplerFx),placed:rows.slice(1).every(h=>h.querySelector('button')?.dataset?.placed==='true'&&!h.querySelector('input')?.disabled),checked:rows.every(h=>!h.querySelector('input')?.checked)};})()`);
    if(initialSamplerFxDom?.chain===defaultSamplerChain&&initialSamplerFxDom.letters.join('')==='reverse'+defaultSamplerChain)break;
    await delay(50);
  }
  assert(initialSamplerFxDom?.chain===defaultSamplerChain&&initialSamplerFxDom.letters.join('')==='reverse'+defaultSamplerChain&&initialSamplerFxDom.placed&&initialSamplerFxDom.checked,'New sampler card shows all matching default FX links immediately on first paint: '+JSON.stringify(initialSamplerFxDom));
  const setPad=async(selector,value)=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});e.value=${JSON.stringify(value)};e.dispatchEvent(new Event('input',{bubbles:true}));e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
  const samplerRequest=async(payload)=>await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({...${JSON.stringify(payload)},generation:s.generation,expiresAt:Date.now()+4000});})()`);
  // Existing per-pad controls dispatch absolute or toggle actions and reconcile.
  await evaluate(`document.querySelector('[data-sampler-mute="0"]').click()`);
  await waitSampler(s=>s.samplers[0].muted!==original0.muted,'Pad mute dispatches');
  await waitPad(0,d=>d.mute===(original0.muted?'MUTE':'UNMUTE')&&d.mutePressed===String(!original0.muted)&&d.muteActive===!original0.muted,'Mute button reconciles from the snapshot');
  await evaluate(`document.querySelector('[data-sampler-mute="0"]').click()`);
  await waitSampler(s=>s.samplers[0].muted===original0.muted,'Pad mute restores');
  await waitPad(0,d=>d.mute===(original0.muted?'UNMUTE':'MUTE')&&d.mutePressed===String(original0.muted)&&d.muteActive===original0.muted,'Mute button restores');
  await evaluate(`document.querySelector('[data-sampler-solo="1"]').click()`);
  await waitSampler(s=>s.samplers[1].solo&&!s.samplers[0].solo,'Pad solo is exclusive');
  await waitPad(1,d=>d.soloPressed==='true'&&d.soloActive,'Pad solo button reconciles');
  await evaluate(`document.querySelector('[data-sampler-solo="1"]').click()`);
  await waitSampler(s=>s.soloId===-1,'Pad solo restores');
  await waitPad(1,d=>d.soloPressed==='false'&&!d.soloActive,'Pad solo button clears');
  await setPad('[data-sampler-param="volume"][data-sampler-id="0"]','0.33');
  await waitSampler(s=>Math.abs(s.samplers[0].volume-0.33)<1e-6,'Pad volume dispatches');
  await waitPad(0,d=>d.volume==='0.33','Pad volume output reconciles');
  await setPad('[data-sampler-param="volume"][data-sampler-id="0"]',String(original0.volume));
  await waitSampler(s=>Math.abs(s.samplers[0].volume-original0.volume)<1e-6,'Pad volume restores');
  await setPad('[data-sampler-param="pan"][data-sampler-id="0"]','7');
  await waitSampler(s=>s.samplers[0].pan===7,'Pad pan dispatches');
  await waitPad(0,d=>d.pan==='7','Pad pan output reconciles');
  await setPad('[data-sampler-param="pan"][data-sampler-id="0"]',String(original0.pan));
  await waitSampler(s=>s.samplers[0].pan===original0.pan,'Pad pan restores');
  await setPad('[data-sampler-param="speed"][data-sampler-id="0"]','1.5');
  await waitSampler(s=>Math.abs(s.samplers[0].speed-1.5)<1e-6,'Pad speed dispatches');
  await waitPad(0,d=>d.speed==='1.50','Pad speed output reconciles');
  await setPad('[data-sampler-param="speed"][data-sampler-id="0"]',String(original0.speed));
  await waitSampler(s=>Math.abs(s.samplers[0].speed-original0.speed)<1e-6,'Pad speed restores');
  await setPad('[data-sampler-name="0"]','Pad A');
  await waitSampler(s=>s.samplers[0].name==='Pad A','Pad name dispatches');
  await waitPad(0,d=>d.name==='Pad A','Pad name reconciles');
  await setPad('[data-sampler-name="0"]',original0.name);
  await waitSampler(s=>s.samplers[0].name===original0.name,'Pad name restores');
  // Real native WAV decode into two pads; the UI refreshes waveform/duration.
  const samplerDir=fs.mkdtempSync(path.join(output,'sampler-ui-'));
  const makeWav=(name,frames,leftAmp,rightAmp)=>{
   const dataBytes=frames*4, buffer=Buffer.alloc(44+dataBytes);
   buffer.write('RIFF',0,'ascii');buffer.writeUInt32LE(36+dataBytes,4);buffer.write('WAVE',8,'ascii');
   buffer.write('fmt ',12,'ascii');buffer.writeUInt32LE(16,16);buffer.writeUInt16LE(1,20);
   buffer.writeUInt16LE(2,22);buffer.writeUInt32LE(initial.sampleRate,24);buffer.writeUInt32LE(initial.sampleRate*4,28);
   buffer.writeUInt16LE(4,32);buffer.writeUInt16LE(16,34);
   buffer.write('data',36,'ascii');buffer.writeUInt32LE(dataBytes,40);
   for(let i=0;i<frames;++i){const t=i/initial.sampleRate;
    buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*440*t)*leftAmp*32767),44+i*4);
    buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*660*t)*rightAmp*32767),46+i*4);}
   const file=path.join(samplerDir,name);fs.writeFileSync(file,buffer);return file;
  };
  const frames=Math.round(initial.sampleRate*0.30);
  const fileA=makeWav('sA.wav',frames,0.55,0.35), fileB=makeWav('sB.wav',frames,0.30,0.60);
  const durationLabel=`${(frames/initial.sampleRate).toFixed(2)} SEC`;
  const beforeLoops=await samplerSnapshot();
  const loopFingerprint=s=>JSON.stringify(s.tracks.map(t=>({waveformId:t.waveformId,length:t.length,state:t.state,undoCount:t.undoCount,redoCount:t.redoCount})));
  const baselineLoops=loopFingerprint(beforeLoops);
  const loadOk=await samplerRequest({operation:'sampler',action:'load',id:0,path:fileA});
  assert(loadOk?.ok,'Native WAV load accepted for sampler 1: '+JSON.stringify(loadOk));
  let loaded=await waitSampler(s=>s.samplers[0].hasClip&&s.samplers[0].clipFrames===frames&&s.samplers[0].name==='sA.wav'&&Array.isArray(s.samplers[0].waveformPeaks)&&s.samplers[0].waveformPeaks.length===64&&s.samplers[0].waveformPeaks.some(p=>p>0.1),'Sampler 1 loaded snapshot reconciles');
  assert(!loaded.samplers[0].playing&&loaded.samplers[0].state==='stopped'&&loaded.samplers[0].clipId>0,'Loaded sampler reports stopped/identity');
  let domLoaded=await waitPad(0,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&!d.actionDisabled&&!d.loopDisabled&&!d.reverseDisabled&&!d.normalizeDisabled&&d.duration===durationLabel&&d.drawn>100,'Loaded pad reconciles waveform/state');
  assert.equal(domLoaded.name,'sA.wav','Loaded pad name is the decoded filename');
  assert((await samplerRequest({operation:'sampler',action:'load',id:1,path:fileB}))?.ok,'Native WAV load accepted for sampler 2');
  await waitSampler(s=>s.samplers[1].hasClip&&s.samplers[1].clipFrames===frames&&s.samplers[1].name==='sB.wav','Sampler 2 loaded snapshot reconciles');
  await waitPad(1,d=>d.state==='stopped'&&d.status==='READY'&&!d.reverseDisabled&&!d.normalizeDisabled&&d.duration===durationLabel&&d.drawn>100,'Sampler 2 pad reconciles');
  // Existing REVERSE/NORMALIZE pad buttons dispatch through the shared request,
  // stop sounding playback, publish fresh clip/waveform state and return to the
  // truthful empty-pad disabled guard after clear.
  const transformFrames=frames;
  const makeTransformWav=name=>{
   const dataBytes=transformFrames*4, buffer=Buffer.alloc(44+dataBytes);
   buffer.write('RIFF',0,'ascii');buffer.writeUInt32LE(36+dataBytes,4);buffer.write('WAVE',8,'ascii');
   buffer.write('fmt ',12,'ascii');buffer.writeUInt32LE(16,16);buffer.writeUInt16LE(1,20);
   buffer.writeUInt16LE(2,22);buffer.writeUInt32LE(initial.sampleRate,24);buffer.writeUInt32LE(initial.sampleRate*4,28);
   buffer.writeUInt16LE(4,32);buffer.writeUInt16LE(16,34);
   buffer.write('data',36,'ascii');buffer.writeUInt32LE(dataBytes,40);
   for(let i=0;i<transformFrames;++i){
    const t=i/initial.sampleRate, progress=transformFrames>1?i/(transformFrames-1):0;
    const rise=0.05+0.50*progress, rightRise=0.08+0.47*progress;
    buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*330*t)*rise*32767),44+i*4);
    buffer.writeInt16LE(Math.round(Math.sin(2*Math.PI*550*t)*rightRise*32767),46+i*4);
   }
   const file=path.join(samplerDir,name);fs.writeFileSync(file,buffer);return file;
  };
  const fileC=makeTransformWav('sC.wav');
  const emptyPad2=await padDom(2);
  assert(emptyPad2.reverseDisabled&&emptyPad2.normalizeDisabled,'Empty pad transform buttons stay disabled truthfully');
  assert((await samplerRequest({operation:'sampler',action:'load',id:2,path:fileC}))?.ok,'Transform fixture load accepted');
  const loadedC=await waitSampler(s=>s.samplers[2].hasClip&&s.samplers[2].clipFrames===transformFrames&&s.samplers[2].waveformPeaks?.length===64&&s.samplers[2].waveformPeaks.some(p=>p>0.3),'Transform fixture loaded');
  await waitPad(2,d=>d.state==='stopped'&&d.status==='READY'&&!d.reverseDisabled&&!d.normalizeDisabled&&d.drawn>100,'Transform pad enabled with waveform');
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
  const initialC=loadedC.samplers[2], initialCanvas=await canvasSignature(2);
  const initialLow=peaksEnergy(initialC.waveformPeaks,0,8), initialHigh=peaksEnergy(initialC.waveformPeaks,56,64);
  assert(initialHigh>initialLow*1.5,'Transform fixture waveform rises toward its end: '+JSON.stringify({initialLow,initialHigh}));
  await evaluate(`document.querySelector('[data-sampler-action="2"]').click()`);
  await waitSampler(s=>s.samplers[2].playing,'Transform pad plays before reverse');
  await evaluate(`document.querySelector('[data-sampler-reverse="2"]').click()`);
  const reversed=await waitSampler(s=>!s.samplers[2].playing&&s.samplers[2].hasClip&&s.samplers[2].clipId!==initialC.clipId&&s.samplers[2].clipFrames===transformFrames,'Pad reverse stops playback and publishes a fresh clip identity');
  await waitPad(2,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&d.actionPressed==='false'&&!d.reverseDisabled&&!d.normalizeDisabled,'Reversed pad state reconciles');
  const reversedLow=peaksEnergy(reversed.samplers[2].waveformPeaks,0,8), reversedHigh=peaksEnergy(reversed.samplers[2].waveformPeaks,56,64);
  assert(reversedLow>reversedHigh*1.5,'Reverse flips the published waveform peaks: '+JSON.stringify({reversedLow,reversedHigh}));
  const reversedCanvas=await canvasSignature(2);
  assert(reversedCanvas!==initialCanvas,'Reverse redraws the native pad waveform');
  await evaluate(`document.querySelector('[data-sampler-normalize="2"]').click()`);
  const normalized=await waitSampler(s=>s.samplers[2].hasClip&&s.samplers[2].clipId!==reversed.samplers[2].clipId&&!s.samplers[2].playing&&s.samplers[2].waveformPeaks?.length===64&&Math.max(...s.samplers[2].waveformPeaks.map(Number))>0.9,'Pad normalize publishes peak-normalized waveform');
  await waitPad(2,d=>d.state==='stopped'&&d.status==='READY'&&!d.reverseDisabled&&!d.normalizeDisabled&&d.drawn>100,'Normalized pad waveform reconciles');
  const normalizedCanvas=await waitCanvasChange(2,reversedCanvas,'Normalize redraws the native pad waveform');
  assert(normalizedCanvas!==reversedCanvas,'Normalize redraws the native pad waveform');
  assert(Math.max(...normalized.samplers[2].waveformPeaks.map(Number))<=1.001,'Normalize peaks stay bounded at 0 dBFS');
  assert((await samplerRequest({operation:'sampler',action:'clear',id:2}))?.ok,'Transform fixture clear accepted');
  await waitSampler(s=>!s.samplers[2].hasClip&&s.samplers[2].state==='empty','Transform fixture clears');
  await waitPad(2,d=>d.state==='empty'&&d.reverseDisabled&&d.normalizeDisabled&&d.drawn===0,'Cleared pad transform buttons restore disabled guard');
  // Play/stop through the pad action; one-shot completion must clear playing.
  await evaluate(`document.querySelector('[data-sampler-action="0"]').click()`);
  await waitSampler(s=>s.samplers[0].playing,'Pad play dispatches');
  await waitPad(0,d=>d.state==='playing'&&d.status==='PLAYING'&&d.action==='STOP'&&d.actionPressed==='true','Playing pad reconciles');
  await evaluate(`document.querySelector('[data-sampler-action="0"]').click()`);
  await waitSampler(s=>!s.samplers[0].playing,'Pad stop dispatches');
  await waitPad(0,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&d.actionPressed==='false','Stopped pad reconciles');
  await evaluate(`document.querySelector('[data-sampler-loop="0"]').click()`);
  await waitSampler(s=>!s.samplers[0].looping,'Pad loop off dispatches');
  await waitPad(0,d=>d.loopPressed==='false'&&d.badgeHidden===true,'Loop button/badge reconcile');
  const oneShotStart=await samplerSnapshot();
  await evaluate(`document.querySelector('[data-sampler-action="0"]').click()`);
  const completed=await waitSampler(s=>!s.samplers[0].playing&&s.samplers[0].hasClip&&s.samplers[0].clipId===oneShotStart.samplers[0].clipId,'One-shot completion clears playing without dropping the clip');
  assert(completed.samplers[0].state==='stopped','Completed one-shot reports stopped');
  await waitPad(0,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY'&&d.actionPressed==='false','One-shot pad leaves no stale playing state');
  await evaluate(`document.querySelector('[data-sampler-loop="0"]').click()`);
  await waitSampler(s=>s.samplers[0].looping,'Pad loop restores');
  // stopAll reconciles both pads and clears only explicit clear.
  await evaluate(`document.querySelector('[data-sampler-action="0"]').click()`);
  await evaluate(`document.querySelector('[data-sampler-action="1"]').click()`);
  await waitSampler(s=>s.samplers[0].playing&&s.samplers[1].playing,'Both pads playing');
  const stopAllReply=await samplerRequest({operation:'sampler',action:'stopAll'});
  assert(stopAllReply?.ok,'Native stopAll accepted');
  await waitSampler(s=>!s.samplers[0].playing&&!s.samplers[1].playing&&s.samplers[0].hasClip&&s.samplers[1].hasClip,'stopAll clears both playing flags');
  await waitPad(0,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY','Pad 1 reconcilies after stopAll');
  await waitPad(1,d=>d.state==='stopped'&&d.status==='READY'&&d.action==='PLAY','Pad 2 reconcilies after stopAll');
  assert((await samplerRequest({operation:'sampler',action:'clear',id:0}))?.ok,'Native clear accepted');
  let cleared=await waitSampler(s=>!s.samplers[0].hasClip&&s.samplers[0].state==='empty'&&s.samplers[1].hasClip,'Clear reconciles hasClip empty');
  assert(!cleared.samplers[0].playing,'Cleared pad stops playing');
  await waitPad(0,d=>d.state==='empty'&&d.status==='EMPTY'&&d.action==='PLAY'&&d.actionDisabled&&d.loopDisabled&&d.reverseDisabled&&d.normalizeDisabled&&d.duration==='NO SAMPLE'&&d.drawn===0,'Cleared pad reconciles disabled empty state');
  await waitSampler(s=>!s.samplers[0].hasClip,'Clear snapshot settled');
  await waitPad(0,d=>d.state==='empty'&&d.status==='EMPTY'&&d.actionDisabled&&d.duration==='NO SAMPLE'&&d.drawn===0,'Cleared pad DOM settled');
  assert(loopFingerprint(await samplerSnapshot())===baselineLoops,'Sampler controls never alter loop clip identity or history');
  fs.rmSync(samplerDir,{recursive:true,force:true});
  console.log('PASS: reference sampler pads reuse original markup and dispatch mute/solo/volume/pan/speed/name/REVERSE/NORMALIZE, decode WAV into waveform, reconcile load/clear/stopAll/one-shot/transform guards and preserve loop clip identity/history');
 }
 // Exercise the original sync controls through APVTS and coherent audio snapshots.
 const timingBefore=await evaluate(`AionNative.request({operation:'snapshot'})`);
 assert(await evaluate(`!document.getElementById('countInAudio').disabled`),'Original SOUND checkbox enabled');
 await evaluate(`document.getElementById('countInAudio').click()`);
 for(let n=0;n<40;++n){if((await evaluate(`AionNative.request({operation:'snapshot'})`)).countInAudio!==timingBefore.countInAudio)break;await delay(50);}
 assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).countInAudio,!timingBefore.countInAudio,'Original SOUND control reaches native owner');
 assert(!(await evaluate(`AionNative.request({operation:'setParameter',id:'countInAudio',value:2})`)).ok,'SOUND rejects nonboolean values');
 for(const [id,value,property] of [['bpmInput',137.5,'syncBpm'],['numBars',1,'syncBars'],['timeSigNum',3,'syncNum'],['timeSigDen',8,'syncDen']]){
   await evaluate(`document.getElementById('${id}').value='${value}';document.getElementById('${id}').dispatchEvent(new Event('change'))`);
   let timed;for(let n=0;n<60;++n){timed=await evaluate(`AionNative.request({operation:'snapshot'})`);if(timed[property]===value)break;await delay(50);}assert.equal(timed[property],value,'Original timing field reaches native owner: '+id);
 }
 for(const mode of ['off','static','dynamic']){
   await evaluate(`document.querySelector('input[name=syncMode][value=${mode}]').click()`);
   let timed;for(let n=0;n<60;++n){timed=await evaluate(`AionNative.request({operation:'snapshot'})`);if(timed.syncMode===['off','static','dynamic'].indexOf(mode))break;await delay(50);}assert.equal(timed.syncMode,['off','static','dynamic'].indexOf(mode));await delay(100);assert.equal(await evaluate(`document.getElementById('markers').children.length`),mode==='off'?0:3,'Original shared-grid beat markers');if(mode==='off')assert.equal(await evaluate(`document.getElementById('playhead').style.left`),'0%','OFF keeps the original timeline playhead at zero');
 }
 for(const id of ['syncBpm','syncBars','syncNum','syncDen','syncMode','countInVisual','countInAudio'])assert((await evaluate(`AionNative.request({operation:'setParameter',id:'${id}',value:${JSON.stringify(timingBefore[id])=== 'true'?1:JSON.stringify(timingBefore[id])==='false'?0:JSON.stringify(timingBefore[id])}})`)).ok);
 assert(!(await evaluate(`AionNative.request({operation:'setParameter',id:'syncBpm',value:0})`)).ok);
 assert(!(await evaluate(`AionNative.request({operation:'setParameter',id:'syncBars',value:1.5})`)).ok);
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'+',code:'Equal',bubbles:true}))`);
 assert(await evaluate(`document.body.classList.contains('mode-overdub')`));
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'-',code:'Minus',bubbles:true}))`);
 assert(await evaluate(`document.body.classList.contains('mode-substitute')&&!document.body.classList.contains('mode-overdub')`));
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'-',code:'Minus',bubbles:true}))`);
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'+',code:'Equal',bubbles:true}))`);
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'*',code:'NumpadMultiply',bubbles:true}))`);
 for(let n=0;n<40;++n){if(await evaluate(`document.body.classList.contains('mode-sus')`))break;await delay(50);}
 assert(await evaluate(`document.body.classList.contains('mode-sus')&&!document.body.classList.contains('mode-overdub')&&document.getElementById('susModeIndicator').style.display!=='none'`),'Original * toggles shared SUS and its indicator over OD');
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'*',code:'NumpadMultiply',bubbles:true}))`);
 for(let n=0;n<40;++n){if(!(await evaluate(`document.body.classList.contains('mode-sus')`)))break;await delay(50);}
 assert(await evaluate(`!document.body.classList.contains('mode-sus')&&document.body.classList.contains('mode-overdub')&&document.getElementById('susModeIndicator').style.display==='none'`),'Second * clears only SUS and restores OD');
 await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'+',code:'Equal',bubbles:true}))`);
 await evaluate(`document.querySelectorAll('.main-tab-btn')[1].click()`);
 assert(await evaluate(`document.getElementById('ws-drone').classList.contains('active')`));
 let droneChainSmoke=null;
  {
   const droneSnapshot=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.equal(await evaluate(`document.querySelectorAll('#drone-instances-container [data-drone]').length`),droneSnapshot.drones.length,'drone rack renders every native drone');
   assert(await evaluate(`!!document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-header]')`),'drone header is the transport control');
   const droneWavControl=await evaluate(`(()=>{const buttons=[...document.querySelectorAll('#drone-instances-container [data-drone-export]')];const b=buttons[0];return b?{count:buttons.length,text:b.textContent,disabled:b.disabled,title:b.title,card:b.closest('[data-drone]')?.dataset.drone}:null;})()`);
   assert(droneWavControl&&droneWavControl.count===droneSnapshot.drones.length&&droneWavControl.card==='0'&&droneWavControl.text==='WAV'&&!droneWavControl.disabled&&droneWavControl.title.includes('Dry/Wet WAV'),'existing drone card WAV control is enabled for dry/wet export only: '+JSON.stringify(droneWavControl));
   assert(!(await evaluate(`!!document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-play], #drone-instances-container [data-drone="0"] [data-drone-mute]')`)),'no replacement header PLAY/MUTE buttons');
   // Fresh-default first-click regression: no chain-field typing, pre-setting or
   // materializing order first. The native snapshot and visible WebView2 links
   // must agree on the canonical order and preserve it through first toggle,
   // restore, panel navigation, explicit empty and custom orders.
   const defaultDroneOrder='QCATFODBVKZG';
   const droneFxLabels=['eQ','Comp','A','disTr','Fuzz','Odrv','Dlay','revB','V','dusK','zigZ','Griz'];
   assert(droneSnapshot.drones.every(d=>d.signalChain===defaultDroneOrder&&d.chain?.order===defaultDroneOrder
     &&!d.chain.equalizer.enabled&&!d.chain.compressor.enabled&&!d.chain.delay.enabled&&!d.chain.reverb.enabled
     &&!d.chain.dusk.enabled&&!d.chain.zigZ.enabled&&!d.chain.griz.enabled&&d.chain.drives.every(x=>!x.enabled)
     &&Number(d.fxMask)===0),'Fresh drones expose the canonical neutral QCATFODBVKZG chain in native state');
   const readDroneDom=async id=>await evaluate(`(()=>{const card=document.querySelector('#drone-instances-container [data-drone="${id}"]');if(!card)return null;const links=card.querySelector('[data-drone-fx-links]');const rows=[...(links?.children||[])];return {chain:card.querySelector('[data-drone-chain]')?.value??null,rows:rows.map(h=>{const t=h.querySelector('input'),b=h.querySelector('button');return {label:b?.textContent??null,link:b?.dataset?.droneFxLink??null,unavailable:h.dataset.droneFxUnavailable??null,disabled:!!t?.disabled,checked:!!t?.checked,toggle:t?.dataset?.droneFx??null};})};})()`);
   const waitDroneDom=async(id,match,label)=>{for(let n=0;n<120;++n){const dom=await readDroneDom(id);if(dom&&match(dom))return dom;await delay(50);}assert.fail('Timed out: '+label+' '+JSON.stringify(await readDroneDom(id)));};
   const awaitDrone=async(id,match,label)=>{for(let n=0;n<160;++n){const s=await evaluate(`AionNative.request({operation:'snapshot'})`);if(match(s.drones[id],s))return s.drones[id];await delay(50);}assert.fail('Timed out: '+label);};
   const freshDom=await waitDroneDom(0,d=>d.chain===defaultDroneOrder&&d.rows.length===droneFxLabels.length&&JSON.stringify(d.rows.map(r=>r.label))===JSON.stringify(droneFxLabels),'fresh default drone links');
   assert.equal(freshDom.rows.filter(r=>r.toggle).length,10,'fresh default drone exposes ten supported effect checkboxes');
   assert.equal(freshDom.rows.filter(r=>r.unavailable).length,2,'fresh default drone shows A/V as preserved unavailable positions');
   assert(freshDom.rows.filter(r=>r.toggle).every(r=>!r.disabled&&!r.checked),'fresh default drone checkboxes start enabled and unchecked');
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="Q"]').click()`);
   await awaitDrone(0,d=>d.signalChain===defaultDroneOrder&&d.chain?.order===defaultDroneOrder&&d.chain.equalizer.enabled===true,'fresh default first Q enable keeps canonical order');
   let qDom=await waitDroneDom(0,d=>d.chain===defaultDroneOrder&&d.rows.length===droneFxLabels.length&&JSON.stringify(d.rows.map(r=>r.label))===JSON.stringify(droneFxLabels)&&d.rows.some(r=>r.toggle==='Q'&&r.checked),'fresh default Q checkbox after first click');
   assert.equal(qDom.rows.find(r=>r.toggle==='Q').checked,true,'first Q click checkbox matches native state after poll');
   assert.equal(qDom.chain,defaultDroneOrder,'first Q click leaves the chain field canonical');
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx-link="Q"]').click()`);
   let nav=null;
   for(let n=0;n<120;++n){
    nav=await evaluate(`(()=>{const tab=document.getElementById('native-fx-tab-drone-0');const mount=document.querySelector('#fx-controls-container > [data-fx-scope="drone"][data-drone-id="0"]');const eq=mount?.querySelector('.retro-module[data-effect-key="eq"]');return {tab:!!tab,active:!!tab?.classList.contains('active'),label:tab?.textContent??null,mount:!!mount,display:mount?.style?.display??null,eq:!!eq,visible:!!eq&&eq.getBoundingClientRect().height>0};})()`);
    if(nav?.active&&nav.display==='grid'&&nav.visible)break;
    await delay(50);
   }
   assert(nav&&nav.tab&&nav.active&&nav.label==='Drone 1'&&nav.mount&&nav.display==='grid'&&nav.eq&&nav.visible,'drone Q link opens the named regular EQ controls panel: '+JSON.stringify(nav));
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="Q"]').click()`);
   await awaitDrone(0,d=>d.signalChain===defaultDroneOrder&&d.chain?.order===defaultDroneOrder&&d.chain.equalizer.enabled===false,'fresh default Q disable keeps canonical order');
   qDom=await waitDroneDom(0,d=>d.chain===defaultDroneOrder&&d.rows.length===droneFxLabels.length&&JSON.stringify(d.rows.map(r=>r.label))===JSON.stringify(droneFxLabels)&&d.rows.some(r=>r.toggle==='Q'&&!r.checked),'fresh default Q checkbox after disable');
   assert.equal(qDom.rows.find(r=>r.toggle==='Q').checked,false,'Q disable checkbox matches native state after poll');
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="C"]').click()`);
   await awaitDrone(0,d=>d.signalChain===defaultDroneOrder&&d.chain?.order===defaultDroneOrder&&d.chain.compressor.enabled===true,'fresh default C enable keeps canonical order');
   const cDom=await waitDroneDom(0,d=>d.chain===defaultDroneOrder&&d.rows.length===droneFxLabels.length&&JSON.stringify(d.rows.map(r=>r.label))===JSON.stringify(droneFxLabels)&&d.rows.some(r=>r.toggle==='C'&&r.checked),'fresh default C checkbox after first click');
   assert.equal(cDom.rows.find(r=>r.toggle==='C').checked,true,'another fresh-default checkbox keeps all links and matches native state');
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="C"]').click()`);
   await awaitDrone(0,d=>d.signalChain===defaultDroneOrder&&d.chain?.order===defaultDroneOrder&&d.chain.compressor.enabled===false,'fresh default C disable keeps canonical order');
   // Explicit empty chain stays empty; no fallback links appear after reset or an
   // effect-only edit that omits the displayed order.
   assert((await evaluate(`AionNative.request({operation:'drone',action:'chainReset',id:1})`)).ok,'explicit empty drone fixture reset accepted');
   await awaitDrone(1,d=>d.signalChain===''&&d.chain?.order===''&&Number(d.fxMask)===0,'explicit empty drone state');
   let emptyDom=await waitDroneDom(1,d=>d.chain===''&&d.rows.length===0,'explicit empty drone links');
   assert.equal(emptyDom.rows.length,0,'explicit empty drone renders no fallback links');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:1,effect:'compressor',enabled:true})`)).ok,'effect-only edit on explicit empty chain accepted');
   await awaitDrone(1,d=>d.signalChain===''&&d.chain?.order===''&&d.chain.compressor.enabled===true,'explicit empty chain survives effect-only edit');
   emptyDom=await waitDroneDom(1,d=>d.chain===''&&d.rows.length===0,'explicit empty chain after effect-only edit');
   assert.equal(emptyDom.rows.length,0,'effect-only edit does not restore default links on explicit empty chain');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'chainReset',id:1})`)).ok,'explicit empty drone fixture clear accepted');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:1,order:${JSON.stringify(defaultDroneOrder)}})`)).ok,'drone 1 restored to canonical default order');
   await awaitDrone(1,d=>d.signalChain===defaultDroneOrder&&d.chain?.order===defaultDroneOrder&&Number(d.fxMask)===0,'drone 1 canonical default restored');
   // Custom order survives first checkbox click and all links remain exact.
   assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:2,order:'CQ'})`)).ok,'custom drone order fixture accepted');
   let customDom=await waitDroneDom(2,d=>d.chain==='CQ'&&JSON.stringify(d.rows.map(r=>r.label))===JSON.stringify(['Comp','eQ']),'custom drone order links');
   assert.deepEqual(customDom.rows.map(r=>r.label),['Comp','eQ'],'custom drone order renders its exact links');
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="2"] [data-drone-fx="C"]').click()`);
   await awaitDrone(2,d=>d.signalChain==='CQ'&&d.chain?.order==='CQ'&&d.chain.compressor.enabled===true,'custom order survives first checkbox click');
   customDom=await waitDroneDom(2,d=>d.chain==='CQ'&&JSON.stringify(d.rows.map(r=>r.label))===JSON.stringify(['Comp','eQ'])&&d.rows.some(r=>r.toggle==='C'&&r.checked),'custom order links after first click');
   assert.equal(customDom.rows.find(r=>r.toggle==='C').checked,true,'custom order checkbox matches native state');
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="2"] [data-drone-fx="C"]').click()`);
   await awaitDrone(2,d=>d.signalChain==='CQ'&&d.chain?.order==='CQ'&&d.chain.compressor.enabled===false,'custom order survives checkbox restore');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:2,order:${JSON.stringify(defaultDroneOrder)}})`)).ok,'custom drone order fixture restored to canonical default');
   await waitDroneDom(2,d=>d.chain===defaultDroneOrder&&d.rows.length===droneFxLabels.length&&d.rows.every(r=>!r.toggle||!r.checked),'custom drone restored canonical default');
   const droneStage=async()=>(await evaluate(`AionNative.request({operation:'snapshot'})`)).drones[0].state;
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-header]').click()`);
   let stage='stopped';
   for(let n=0;n<80;++n){stage=await droneStage();if(stage==='playing'||stage==='armed')break;await delay(50);}
   assert(stage==='playing'||stage==='armed','drone header starts the native bank');
   if(snapshot.audioReady){
    const droneSoloBefore=await evaluate(`(()=>{const b=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]');return b?{disabled:b.disabled,pressed:b.getAttribute('aria-pressed'),text:b.textContent}:null;})()`);
    assert(droneSoloBefore&&!droneSoloBefore.disabled&&droneSoloBefore.pressed==='false'&&droneSoloBefore.text==='SOLO','drone card SOLO is enabled with audio readiness and reflects accepted state');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]').click()`);
    let rackSoloOn=null;
    for(let n=0;n<80;++n){rackSoloOn=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const b=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]');return {id:s.droneSoloId,solo:s.drones[0].solo,pressed:b?.getAttribute('aria-pressed')};})()`);if(rackSoloOn.id===0&&rackSoloOn.solo&&rackSoloOn.pressed==='true')break;await delay(50);}
    assert(rackSoloOn.id===0&&rackSoloOn.solo&&rackSoloOn.pressed==='true','drone card SOLO dispatches the shared native solo command and reflects aria-pressed');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]').click()`);
    let rackSoloOff=null;
    for(let n=0;n<80;++n){rackSoloOff=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const b=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-solo]');return {id:s.droneSoloId,solo:s.drones[0].solo,pressed:b?.getAttribute('aria-pressed')};})()`);if(rackSoloOff.id===-1&&!rackSoloOff.solo&&rackSoloOff.pressed==='false')break;await delay(50);}
    assert(rackSoloOff.id===-1&&!rackSoloOff.solo&&rackSoloOff.pressed==='false','repeat drone card SOLO toggles off and clears aria-pressed');
   }
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-header]').click()`);
   let stopped=false;
   for(let n=0;n<160;++n){stage=await droneStage();if(stage==='stopped'){stopped=true;break;}await delay(50);}
   assert(stopped,'drone header stops the native bank');
   // The visible Noise/LFO controls must reach the shared native settings, not
   // only repaint their own labels.
   const droneParams=async()=>(await evaluate(`AionNative.request({operation:'snapshot'})`)).drones[0].params;
   const setDroneSlider=async(key,value)=>{
    await evaluate(`(()=>{const el=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-param="${key}"]');el.value='${value}';el.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    let params;
    for(let n=0;n<60;++n){params=await droneParams();if(Math.abs(Number(params[key])-value)<1e-6)break;await delay(50);}
    assert(Math.abs(Number(params[key])-value)<1e-6,'Visible drone '+key+' control reaches shared native settings: '+JSON.stringify(params?.[key]));
   };
   await setDroneSlider('noiseMix',0.8);
   await setDroneSlider('lfoRate',7);
   await setDroneSlider('lfoDepth',400);
   await evaluate(`(()=>{const el=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-select="noiseType"]');el.selectedIndex=2;el.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let noiseParams;
   for(let n=0;n<60;++n){noiseParams=await droneParams();if(Number(noiseParams.noiseType)===2)break;await delay(50);}
   assert(Number(noiseParams.noiseType)===2,'Visible drone noise type control reaches shared native settings');
   // Drone card FX CHAIN preset selector: shared catalog, honest factory
   // applicability, stable user IDs, rapid ordering, disabled rollback and reload.
   const chainBefore=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalDrone0Chain=chainBefore.drones[0].signalChain||'';
   const originalLoopChain=chainBefore.tracks[19].signalChain||'';
   const chainSetFixture=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'signalChain',action:'set',track:19,order:'BQ',generation:s.generation,expiresAt:Date.now()+3000});})()`);
   assert(chainSetFixture.ok,'loop 19 chain fixture accepted for drone preset');
   for(let n=0;n<80;++n){if((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks[19].signalChain==='BQ')break;await delay(50);}
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks[19].signalChain,'BQ','loop 19 chain fixture reaches native state');
   const smokePresetName='SMOKE DRONE CHAIN '+Date.now().toString(36)+Math.random().toString(36).slice(2,5);
   const savedSmokePreset=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'saveChainPreset',target:'loop',track:19,name:${JSON.stringify(smokePresetName)},generation:s.generation});})()`);
   assert(savedSmokePreset.ok&&savedSmokePreset.chainPreset&&Number.isInteger(Number(savedSmokePreset.chainPreset.id)),'smoke user chain preset saved with stable ID');
   const smokePresetId=Number(savedSmokePreset.chainPreset.id);
   const smokeUserValue='user:'+smokePresetId;
   const unsupportedPresetName='SMOKE DRONE UNSUPPORTED '+Date.now().toString(36)+Math.random().toString(36).slice(2,5);
   assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return (await AionNative.request({operation:'signalChain',action:'set',track:19,order:'VQ',generation:s.generation,expiresAt:Date.now()+3000})).ok;})()`)),'unsupported loop order fixture admitted');
   for(let n=0;n<80;++n){if((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks?.[19]?.signalChain==='VQ')break;await delay(50);}
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks[19].signalChain,'VQ','unsupported loop order fixture reached native state');
   const savedUnsupportedPreset=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const b=await AionNative.request({operation:'mixer',action:'saveChainPreset',target:'loop',track:19,name:${JSON.stringify(unsupportedPresetName)},generation:s.generation});return {b:b.ok,id:b.chainPreset?.id};})()`);
   assert(savedUnsupportedPreset.b&&Number.isInteger(Number(savedUnsupportedPreset.id)),'unsupported drone user preset fixture saved');
   const unsupportedPresetId=Number(savedUnsupportedPreset.id);
   assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return (await AionNative.request({operation:'signalChain',action:'set',track:19,order:'BQ',generation:s.generation,expiresAt:Date.now()+3000})).ok;})()`)),'restore supported loop order fixture admitted');
   for(let n=0;n<80;++n){if((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks?.[19]?.signalChain==='BQ')break;await delay(50);}
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks[19].signalChain,'BQ','supported loop order fixture restored');
   const unsupportedUserValue='user:'+unsupportedPresetId;
   droneChainSmoke={presetId:smokePresetId,userValue:smokeUserValue,name:smokePresetName,unsupportedPresetId,unsupportedUserValue,originalDrone0Chain,originalLoopChain};
   let dronePresetOption=null;
   for(let n=0;n<80;++n){
    dronePresetOption=await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-chain-preset]');if(!s)return null;const options=[...s.options].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled,title:o.title}));return {disabled:s.disabled,aria:s.getAttribute('aria-label'),value:s.value,options};})()`);
    if(dronePresetOption&&dronePresetOption.options.some(o=>o.value===smokeUserValue))break;
    await delay(50);
   }
   assert(dronePresetOption&&!dronePresetOption.disabled,'drone card FX CHAIN preset selector is enabled');
   assert.equal(dronePresetOption.aria,'Drone FX Chain Preset');
   const dronePlaceholder=dronePresetOption.options[0];
   const droneMaster=dronePresetOption.options.find(o=>o.value==='factory:Master Glue');
   const droneVocal=dronePresetOption.options.find(o=>o.value==='factory:Vocal Air');
   const droneUser=dronePresetOption.options.find(o=>o.value===smokeUserValue);
   assert(dronePlaceholder&&dronePlaceholder.value===''&&dronePlaceholder.text==='-- CHAIN --'&&!dronePlaceholder.disabled,'drone selector keeps its placeholder option');
   assert(droneMaster&&!droneMaster.disabled&&droneMaster.text==='[CHAIN] Master Glue','supported factory preset stays selectable');
   assert(droneVocal&&!droneVocal.disabled&&droneVocal.text==='[CHAIN] Vocal Air','curated factory preset is adapted to drone-supported effects');
   assert(droneUser&&!droneUser.disabled&&droneUser.text==='[CHAIN] '+smokePresetName,'saved user preset appears once through stable ID');
   const unsupportedOption=dronePresetOption.options.find(o=>o.value===droneChainSmoke.unsupportedUserValue);
   assert(unsupportedOption&&unsupportedOption.disabled&&unsupportedOption.title.includes('V'),'saved user chain with unsupported drone effect stays listed but disabled');
   assert.equal(dronePresetOption.value,'','drone selector starts at placeholder');
   const fireRapid=await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-chain-preset]');const fire=value=>{s.value=value;s.dispatchEvent(new Event('change',{bubbles:true}));};fire('factory:Master Glue');fire(${JSON.stringify(smokeUserValue)});return s.value;})()`);
   assert.equal(fireRapid,'','drone selector resets immediately between rapid choices');
   let droneRecalled=null;
   for(let n=0;n<120;++n){
    droneRecalled=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const card=document.querySelector('#drone-instances-container [data-drone="0"]');return {order:s.drones[0].signalChain,chainOrder:s.drones[0].chain?.order,noiseMix:s.drones[0].params.noiseMix,chainField:card?.querySelector('[data-drone-chain]')?.value,selectValue:card?.querySelector('[data-drone-chain-preset]')?.value,hasB:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx-link="B"]'),bToggle:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx="B"]'),unavailableB:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx-unavailable="B"]'),qLink:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx-link="Q"]')};})()`);
    if(droneRecalled.order==='BQ'&&droneRecalled.chainField==='BQ'&&droneRecalled.selectValue===''&&droneRecalled.hasB&&droneRecalled.bToggle&&!droneRecalled.unavailableB&&droneRecalled.qLink)break;
    await delay(50);
   }
   assert.equal(droneRecalled.order,'BQ','rapid factory then user preset recall ends in request order');
   assert.equal(droneRecalled.chainOrder,'BQ','native drone chain stores recalled user order');
   assert(Math.abs(Number(droneRecalled.noiseMix)-0.8)<1e-6,'chain preset recall preserves drone settings');
   assert.equal(droneRecalled.chainField,'BQ','drone card chain field follows recalled native order');
   assert.equal(droneRecalled.selectValue,'','drone preset selector returns to placeholder after recall');
   assert(droneRecalled.hasB&&droneRecalled.bToggle&&!droneRecalled.unavailableB&&droneRecalled.qLink,'drone links expose supported colored B Reverb alongside Q without an unavailable placeholder');
   await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-chain-preset]');s.value=${JSON.stringify(droneChainSmoke.unsupportedUserValue)};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let droneRejected=null;
   for(let n=0;n<80;++n){
    droneRejected=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const card=document.querySelector('#drone-instances-container [data-drone="0"]');return {order:s.drones[0].signalChain,chainField:card?.querySelector('[data-drone-chain]')?.value,selectValue:card?.querySelector('[data-drone-chain-preset]')?.value,status:document.getElementById('native-status').textContent};})()`);
    if(droneRejected.order==='BQ'&&droneRejected.chainField==='BQ'&&droneRejected.selectValue===''&&droneRejected.status.includes('unsupported'))break;
    await delay(50);
   }
   assert.equal(droneRejected.order,'BQ','disabled user chain choice leaves native chain unchanged');
   assert.equal(droneRejected.chainField,'BQ','disabled user chain choice rolls back card chain display: '+JSON.stringify(droneRejected));
   assert.equal(droneRejected.selectValue,'','disabled user chain choice returns selector to placeholder');
   assert(droneRejected.status.includes('V')&&droneRejected.status.includes('unsupported'),'disabled user chain choice surfaces honest unsupported feedback');
   // Factory drone synth PRST selector: shared native catalog, parameter-only
   // recall preserving notes/CLR/FX/unrelated params, rapid ordering, fail-closed
   // unknown selection status and reload persistence.
   const synthPresetBefore=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0];return {order:d.signalChain,chain:d.chain,steps:d.steps,gates:d.gates,vels:d.vels,revision:s.droneParamRevisions[0],catalog:s.dronePresets};})()`);
   assert.equal(synthPresetBefore.catalog.length,48,'native snapshot exposes 23 analog plus 25 model-specific factory synth presets once');
   const analogCatalog=synthPresetBefore.catalog.filter(entry=>Number(entry.model)===0);
   assert.equal(analogCatalog.length,23,'23 analog factory presets keep model 0');
   assert.deepEqual(analogCatalog.slice(0,7).map(entry=>entry.name),['Init','Goth Pad','Witch Lead','Summit Drone','Cinematic','Deep Space','Anxiety'],'Ambient/Drone order is exact');
   assert.deepEqual(analogCatalog.slice(7,18).map(entry=>entry.name),['Dark Kick','Syn Tom','Indus Cymbal','Metal Crash','Noise Hat','Industrial Snare','Data Stream','Happy Kick','Happy Snare','Happy Hihat','Happy Tom'],'Rhythm/Perc order is exact');
   assert.deepEqual(analogCatalog.slice(18,22).map(entry=>entry.name),['Cold Bass','Doppelganger','Acid Rain','Happy Pluck'],'Bass/Lead order is exact');
   assert.equal(analogCatalog[22].name,'Broken Circuit','FX/Other analog preset is exact');
   assert(analogCatalog.every(entry=>entry.group===['Ambient/Drone','Ambient/Drone','Ambient/Drone','Ambient/Drone','Ambient/Drone','Ambient/Drone','Ambient/Drone','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Rhythm/Perc','Bass/Lead','Bass/Lead','Bass/Lead','Bass/Lead','FX/Other'][analogCatalog.indexOf(entry)]),'analog group metadata matches exact reference membership');
   const brokenCatalog=synthPresetBefore.catalog.find(entry=>entry.name==='Broken Circuit');
   assert(brokenCatalog&&brokenCatalog.available&&brokenCatalog.params.envMod===-1000&&brokenCatalog.params.lfoRate===45,'native synth preset catalog keeps reference edge values');
   await setDroneSlider('drive',42);
   await setDroneSlider('pan',0.4);
   await setDroneSlider('vibratoRate',7);
   assert((await evaluate(`AionNative.request({operation:'drone',action:'param',id:0,key:'scale',value:3})`)).ok,'scale fixture for synth preset preserved');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'param',id:0,key:'rate',value:16})`)).ok,'rate fixture for synth preset preserved');
   const setupSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {revision:s.droneParamRevisions[0]};})()`);
   for(let n=0;n<80;++n){
    const synced=await evaluate(`(()=>{const card=document.querySelector('#drone-instances-container [data-drone="0"]');return card?.dataset.droneParamRevision===${JSON.stringify(String(setupSynth.revision))};})()`);
    if(synced)break;
    await delay(50);
   }
   let synthPresetUi=null;
   for(let n=0;n<80;++n){
    synthPresetUi=await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');if(!s)return null;const options=[...s.options].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled,title:o.title}));return {disabled:s.disabled,aria:s.getAttribute('aria-label'),value:s.value,title:s.title,placeholder:options[0],options};})()`);
    if(synthPresetUi&&synthPresetUi.options.length===24)break;
    await delay(50);
   }
   assert(synthPresetUi&&!synthPresetUi.disabled,'drone card PRST selector is enabled');
   assert.equal(synthPresetUi.aria,'Drone Preset');
   assert.equal(synthPresetUi.placeholder.value,'');assert.equal(synthPresetUi.placeholder.text,'-- PRESET --');assert(!synthPresetUi.placeholder.disabled,'drone PRST keeps its placeholder');
   assert.equal(synthPresetUi.options.length,24,'drone PRST lists placeholder plus every factory preset');
   assert(synthPresetUi.options.some(o=>o.value==='Broken Circuit'&&!o.disabled)&&synthPresetUi.options.some(o=>o.value==='Indus Cymbal'&&!o.disabled),'factory synth presets are selectable');
   if(synthPresetUi.value!==''){
    await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');s.value='';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    let restoredPresetCleared=null;
    for(let n=0;n<80;++n){
     restoredPresetCleared=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const sel=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');return {preset:s.drones[0].synthPreset,value:sel?.value};})()`);
     if(restoredPresetCleared.preset===''&&restoredPresetCleared.value==='')break;
     await delay(50);
    }
    assert.equal(restoredPresetCleared.preset,'','placeholder clears a recalled synth preset remembered across launches');
    assert.equal(restoredPresetCleared.value,'','restored PRST selector returns to placeholder after clear');
    synthPresetUi.value=restoredPresetCleared.value;
   }
   assert.equal(synthPresetUi.value,'','drone PRST starts at placeholder');
   const presetBeforeBroken=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0];return {revision:s.droneParamRevisions[0],order:d.signalChain,chainField:document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-chain]')?.value};})()`);
   await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');s.value='Broken Circuit';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let synthPresetRecalled=null;
   for(let n=0;n<120;++n){
    synthPresetRecalled=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],card=document.querySelector('#drone-instances-container [data-drone="0"]');const sel=card?.querySelector('[data-drone-preset]');const param=k=>card?.querySelector('[data-drone-param="'+k+'"]')?.value??null;const select=k=>card?.querySelector('[data-drone-select="'+k+'"]')?.value??null;const filterSelect=card?.querySelector('[data-drone-select="filterType"]');return {synthPreset:d.synthPreset,revision:s.droneParamRevisions[0],order:d.signalChain,chain:d.chain,steps:d.steps,gates:d.gates,vels:d.vels,chainField:card?.querySelector('[data-drone-chain]')?.value,selectorValue:sel?.value,selectorDisabled:sel?.disabled,params:d.params,sliders:{envMod:param('envMod'),fmAmt:param('fmAmt'),lfoRate:param('lfoRate'),drive:param('drive'),pan:param('pan'),vibratoRate:param('vibratoRate')},selects:{filterType:select('filterType'),scale:select('scale'),rate:select('rate')},filterTypeIndex:filterSelect?.selectedIndex??null,filterTypeOptions:filterSelect?[...filterSelect.options].map(o=>o.value):[],status:document.getElementById('native-status')?.textContent};})()`);
    if(synthPresetRecalled.synthPreset==='Broken Circuit'&&synthPresetRecalled.params.envMod===-1000&&synthPresetRecalled.params.lfoRate===45&&synthPresetRecalled.selectorValue==='Broken Circuit'&&synthPresetRecalled.sliders.envMod==='-1000'&&synthPresetRecalled.sliders.fmAmt==='1000'&&synthPresetRecalled.sliders.lfoRate==='45'&&synthPresetRecalled.selects.filterType==='bandpass'&&synthPresetRecalled.filterTypeIndex===2&&synthPresetRecalled.selects.scale==='3'&&synthPresetRecalled.selects.rate==='16')break;
    await delay(50);
   }
   assert.equal(synthPresetRecalled.synthPreset,'Broken Circuit','drone PRST recalls the exact factory preset through native state: '+JSON.stringify(synthPresetRecalled));
   assert(synthPresetRecalled.revision>presetBeforeBroken.revision,'drone PRST recall advances native parameter revision');
   assert(Math.abs(Number(synthPresetRecalled.params.envMod)+1000)<1e-6&&Math.abs(Number(synthPresetRecalled.params.lfoRate)-45)<1e-6&&Math.abs(Number(synthPresetRecalled.params.fmAmt)-1000)<1e-6&&Math.abs(Number(synthPresetRecalled.params.noiseMix)-0.25)<1e-6&&Number(synthPresetRecalled.params.filterType)===2,'drone PRST updates native synth parameters');
   assert(Math.abs(Number(synthPresetRecalled.params.drive)-42)<1e-6&&Math.abs(Number(synthPresetRecalled.params.pan)-0.4)<1e-6&&Math.abs(Number(synthPresetRecalled.params.vibratoRate)-7)<1e-6&&Number(synthPresetRecalled.params.scale)===3&&Math.abs(Number(synthPresetRecalled.params.rate)-16)<1e-6,'drone PRST leaves unrelated parameters untouched');
   assert.equal(JSON.stringify(synthPresetRecalled.steps),JSON.stringify(synthPresetBefore.steps),'drone PRST preserves note pitches');
   assert.equal(JSON.stringify(synthPresetRecalled.gates),JSON.stringify(synthPresetBefore.gates),'drone PRST preserves note gates/CLR');
   assert.equal(JSON.stringify(synthPresetRecalled.vels),JSON.stringify(synthPresetBefore.vels),'drone PRST preserves note velocities');
   assert.equal(JSON.stringify(synthPresetRecalled.chain),JSON.stringify(synthPresetBefore.chain),'drone PRST preserves FX chain settings');
   assert.equal(synthPresetRecalled.order,'BQ','drone PRST preserves chain order');
   assert.equal(synthPresetRecalled.chainField,'BQ','drone PRST repaints preserved chain field');
   assert.equal(synthPresetRecalled.selectorValue,'Broken Circuit','drone PRST shows the accepted preset name');
   assert.equal(synthPresetRecalled.sliders.envMod,'-1000','visible envMod slider follows recalled negative preset value');
   assert.equal(synthPresetRecalled.sliders.fmAmt,'1000','visible FM slider follows recalled preset value');
   assert.equal(synthPresetRecalled.sliders.lfoRate,'45','visible LFO rate slider follows recalled preset value');
   assert.equal(synthPresetRecalled.sliders.drive,'42','visible unrelated drive slider stays unchanged');
   assert.deepEqual(synthPresetRecalled.filterTypeOptions,['lowpass','highpass','bandpass','notch'],'filter selector keeps enum option values');
   assert.equal(synthPresetRecalled.selects.filterType,'bandpass','visible filter selector shows recalled enum name');
   assert.equal(synthPresetRecalled.filterTypeIndex,2,'visible filter selector selects recalled index');
   assert.equal(synthPresetRecalled.selects.scale,'3','visible scale selector stays unchanged');
   assert.equal(synthPresetRecalled.selects.rate,'16','visible rate selector stays unchanged');
   const revisionBeforeRapid=synthPresetRecalled.revision;
   await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');const fire=value=>{s.value=value;s.dispatchEvent(new Event('change',{bubbles:true}));};fire('Dark Kick');fire('Broken Circuit');})()`);
   let synthPresetRapid=null;
   for(let n=0;n<120;++n){
    synthPresetRapid=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],card=document.querySelector('#drone-instances-container [data-drone="0"]');const sel=card?.querySelector('[data-drone-preset]');return {synthPreset:d.synthPreset,revision:s.droneParamRevisions[0],envMod:d.params.envMod,lfoRate:d.params.lfoRate,selectorValue:sel?.value,order:d.signalChain};})()`);
    if(synthPresetRapid.synthPreset==='Broken Circuit'&&synthPresetRapid.revision>=revisionBeforeRapid+2&&Math.abs(Number(synthPresetRapid.envMod)+1000)<1e-6&&synthPresetRapid.selectorValue==='Broken Circuit')break;
    await delay(50);
   }
   assert.equal(synthPresetRapid.synthPreset,'Broken Circuit','rapid factory synth preset choices end in request order');
   assert(synthPresetRapid.revision>=revisionBeforeRapid+2&&Math.abs(Number(synthPresetRapid.envMod)+1000)<1e-6&&Math.abs(Number(synthPresetRapid.lfoRate)-45)<1e-6,'rapid synth presets both apply through ordered revisions');
   assert.equal(synthPresetRapid.order,'BQ','rapid synth preset recall keeps chain order');
   assert.equal(synthPresetRapid.selectorValue,'Broken Circuit','rapid synth preset selector settles on the final preset');
   await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');const o=document.createElement('option');o.value='Not A Factory Preset';o.textContent='Not A Factory Preset';s.append(o);s.value='Not A Factory Preset';s.dispatchEvent(new Event('change',{bubbles:true}));o.remove();})()`);
   await delay(150);
   const synthPresetRejected=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],sel=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');return {synthPreset:d.synthPreset,envMod:d.params.envMod,revision:s.droneParamRevisions[0],selectorValue:sel?.value,status:document.getElementById('native-status').textContent};})()`);
   assert.equal(synthPresetRejected.synthPreset,'Broken Circuit','unknown synth preset leaves native preset unchanged');
   assert(Math.abs(Number(synthPresetRejected.envMod)+1000)<1e-6&&synthPresetRejected.revision===synthPresetRapid.revision,'unknown synth preset leaves parameters/revision unchanged');
   assert.equal(synthPresetRejected.selectorValue,'Broken Circuit','unknown synth preset rolls the selector back to the accepted preset');
   assert(/Unknown factory drone preset/.test(synthPresetRejected.status),'unknown synth preset surfaces status feedback');
   droneChainSmoke.synthPreset=Object.assign({},synthPresetBefore,{presetName:'Broken Circuit',chainOrder:'BQ'});
   // User synth preset library SAVE/LOAD on the existing enabled card buttons.
   const userPresetControls=await evaluate(`(()=>{const card=document.querySelector('#drone-instances-container [data-drone="0"]');const save=card?.querySelector('[data-drone-preset-save]'),load=card?.querySelector('[data-drone-preset-load]');return {save:!!save,load:!!load,saveText:save?.textContent,loadText:load?.textContent,saveDisabled:save?.disabled,loadDisabled:load?.disabled,saveTitle:save?.title,loadTitle:load?.title};})()`);
   assert(userPresetControls.save&&userPresetControls.load&&!userPresetControls.saveDisabled&&!userPresetControls.loadDisabled,'drone card SAVE/LOAD controls are enabled');
   assert.equal(userPresetControls.saveText,'SAVE');assert.equal(userPresetControls.loadText,'LOAD');
   assert(userPresetControls.saveTitle.includes('Save current drone synth parameters')&&userPresetControls.loadTitle.includes('Load a saved user drone synth preset'),'enabled drone SAVE/LOAD retain descriptive titles');
   const userSynthBefore=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],card=document.querySelector('#drone-instances-container [data-drone="0"]');return {name:d.name,params:d.params,steps:d.steps,gates:d.gates,vels:d.vels,chain:d.chain,signalChain:d.signalChain,revision:s.droneParamRevisions[0],libraryRevision:s.droneUserPresetRevision,userLibraryCount:(s.droneUserPresets||[]).length};})()`);
   const smokeUserSynthName='SMOKE DRONE SYNTH '+Date.now().toString(36)+Math.random().toString(36).slice(2,5);
   const promptDefault=userSynthBefore.name||'User Drone';
   lastDialog=null;dialogQueue.push({accept:true,promptText:smokeUserSynthName});
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset-save]').click()`);
   assert(lastDialog&&lastDialog.type==='prompt'&&lastDialog.defaultPrompt===promptDefault,'SAVE prompt offers the drone name as default');
   let savedUserSynth=null;
   for(let n=0;n<120;++n){
    savedUserSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],card=document.querySelector('#drone-instances-container [data-drone="0"]');const list=Array.isArray(s.droneUserPresets)?s.droneUserPresets:[];const entry=list.find(item=>item.name===${JSON.stringify(smokeUserSynthName)});return {entry:entry||null,count:list.length,synthPreset:d.synthPreset,revision:s.droneParamRevisions[0],libraryRevision:s.droneUserPresetRevision,selectorValue:card?.querySelector('[data-drone-preset]')?.value,selectorOptions:card?[...card.querySelectorAll('[data-drone-preset] option')].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled,group:o.parentElement?.tagName==='OPTGROUP'?o.parentElement.label:''})):[],status:document.getElementById('native-status')?.textContent};})()`);
    if(savedUserSynth.entry&&savedUserSynth.synthPreset===smokeUserSynthName&&savedUserSynth.selectorValue===smokeUserSynthName&&savedUserSynth.revision>userSynthBefore.revision&&savedUserSynth.libraryRevision>userSynthBefore.libraryRevision)break;
    await delay(50);
   }
   assert(savedUserSynth.entry&&Number.isInteger(savedUserSynth.entry.id)&&savedUserSynth.entry.id>0,'SAVE creates a stable-ID user synth preset: '+JSON.stringify(savedUserSynth));
   assert.equal(savedUserSynth.count,userSynthBefore.userLibraryCount+1,'user synth library lists the newly saved preset once');
   assert(savedUserSynth.revision>userSynthBefore.revision&&savedUserSynth.libraryRevision>userSynthBefore.libraryRevision,'SAVE advances drone parameter and library revisions');
   assert.equal(savedUserSynth.selectorValue,smokeUserSynthName,'PRST selector shows the remembered user preset name');
   const savedUnknownOption=savedUserSynth.selectorOptions.find(o=>o.value===smokeUserSynthName);
   assert(savedUnknownOption&&!savedUnknownOption.disabled&&savedUnknownOption.text===smokeUserSynthName&&savedUnknownOption.group==='User/Other','saved user preset appears enabled under the User/Other optgroup');
   droneChainSmoke.userPresetId=Number(savedUserSynth.entry.id);
   droneChainSmoke.userPresetName=smokeUserSynthName;
   // Mutate a visible synth slider; LOAD must restore it without touching notes/chain.
   await setDroneSlider('cutoff',4320);
   const userSynthMutated=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0];return {cutoff:d.params.cutoff,revision:s.droneParamRevisions[0],libraryRevision:s.droneUserPresetRevision};})()`);
   assert(Math.abs(Number(userSynthMutated.cutoff)-4320)<1e-6,'user preset fixture slider mutation reached native state');
   assert(userSynthMutated.revision>savedUserSynth.revision,'slider mutation advances drone revision');
   for(let n=0;n<80;++n){if(await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"]')?.dataset.droneParamRevision===${JSON.stringify(String(userSynthMutated.revision))}`))break;await delay(50);}
   // Duplicate save fails closed with status feedback and no mutation.
   lastDialog=null;dialogQueue.push({accept:true,promptText:smokeUserSynthName});
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset-save]').click()`);
   let duplicateUserSynth=null;
   for(let n=0;n<120;++n){
    duplicateUserSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {count:(s.droneUserPresets||[]).length,cutoff:s.drones[0].params.cutoff,revision:s.droneParamRevisions[0],libraryRevision:s.droneUserPresetRevision,status:document.getElementById('native-status')?.textContent};})()`);
    if(/already exists/.test(duplicateUserSynth.status))break;
    await delay(50);
   }
   assert.equal(duplicateUserSynth.count,userSynthBefore.userLibraryCount+1,'duplicate user preset save rejected without adding an entry');
   assert(Math.abs(Number(duplicateUserSynth.cutoff)-4320)<1e-6,'duplicate user preset save leaves drone params unchanged');
   assert.equal(duplicateUserSynth.revision,userSynthMutated.revision,'duplicate user preset save leaves drone revision unchanged');
   assert.equal(duplicateUserSynth.libraryRevision,userSynthMutated.libraryRevision,'duplicate user preset save leaves library revision unchanged');
   assert(/already exists/.test(duplicateUserSynth.status),'duplicate user preset save surfaces status feedback');
   // LOAD prompt chooses by name from the shared list and applies atomically.
   lastDialog=null;dialogQueue.push({accept:true,promptText:smokeUserSynthName});
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset-load]').click()`);
   assert(lastDialog&&lastDialog.type==='prompt'&&lastDialog.message.includes('Load Drone Preset')&&lastDialog.message.includes(smokeUserSynthName)&&lastDialog.defaultPrompt===smokeUserSynthName,'LOAD prompt lists saved user presets and defaults to the remembered one');
   let loadedUserSynth=null;
   for(let n=0;n<120;++n){
    loadedUserSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],card=document.querySelector('#drone-instances-container [data-drone="0"]');return {synthPreset:d.synthPreset,revision:s.droneParamRevisions[0],libraryRevision:s.droneUserPresetRevision,params:d.params,steps:d.steps,gates:d.gates,vels:d.vels,chain:d.chain,signalChain:d.signalChain,cutoffSlider:card?.querySelector('[data-drone-param="cutoff"]')?.value,selectorValue:card?.querySelector('[data-drone-preset]')?.value,status:document.getElementById('native-status')?.textContent};})()`);
    if(loadedUserSynth.synthPreset===smokeUserSynthName&&Math.abs(Number(loadedUserSynth.params.cutoff)-Number(userSynthBefore.params.cutoff))<1e-6&&Math.abs(Number(loadedUserSynth.cutoffSlider)-Number(userSynthBefore.params.cutoff))<1e-6)break;
    await delay(50);
   }
   assert.equal(loadedUserSynth.synthPreset,smokeUserSynthName,'LOAD recalls the saved user synth preset by prompt name');
   assert(loadedUserSynth.revision>userSynthMutated.revision&&loadedUserSynth.libraryRevision===userSynthMutated.libraryRevision,'LOAD advances drone revision only');
   assert(Math.abs(Number(loadedUserSynth.params.cutoff)-Number(userSynthBefore.params.cutoff))<1e-6&&Math.abs(Number(loadedUserSynth.params.drive)-Number(userSynthBefore.params.drive))<1e-6&&Math.abs(Number(loadedUserSynth.params.envMod)-Number(userSynthBefore.params.envMod))<1e-6,'LOAD restores saved synth parameters through native state');
   assert.equal(JSON.stringify(loadedUserSynth.steps),JSON.stringify(userSynthBefore.steps),'LOAD preserves note pitches');
   assert.equal(JSON.stringify(loadedUserSynth.gates),JSON.stringify(userSynthBefore.gates),'LOAD preserves note gates/CLR');
   assert.equal(JSON.stringify(loadedUserSynth.vels),JSON.stringify(userSynthBefore.vels),'LOAD preserves note velocities');
   assert.equal(JSON.stringify(loadedUserSynth.chain),JSON.stringify(userSynthBefore.chain),'LOAD preserves FX chain settings');
   assert.equal(loadedUserSynth.signalChain,userSynthBefore.signalChain,'LOAD preserves FX chain order');
   assert.equal(loadedUserSynth.selectorValue,smokeUserSynthName,'LOAD repaints the remembered user preset selector');
   for(let n=0;n<80;++n){if(await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"]')?.dataset.droneParamRevision===${JSON.stringify(String(loadedUserSynth.revision))}`))break;await delay(50);}
   // Restore the factory label/params expected by the existing reload regression;
   // the saved user preset remains in the library for reload persistence cleanup.
   await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');s.value='Broken Circuit';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let restoredFactory=null;
   for(let n=0;n<120;++n){
    restoredFactory=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0];return {synthPreset:d.synthPreset,envMod:d.params.envMod,lfoRate:d.params.lfoRate,fmAmt:d.params.fmAmt,drive:d.params.drive,pan:d.params.pan,cutoff:d.params.cutoff};})()`);
    if(restoredFactory.synthPreset==='Broken Circuit'&&Math.abs(Number(restoredFactory.envMod)+1000)<1e-6&&Math.abs(Number(restoredFactory.lfoRate)-45)<1e-6)break;
    await delay(50);
   }
   assert.equal(restoredFactory.synthPreset,'Broken Circuit','factory PRST can replace a remembered user preset label');
   droneChainSmoke.userSynthPresetPresent=true;
   // Single MODEL dropdown, model-specific applicability, model-aware grouped
   // presets, model user save/rename/recall and compact LIVE controls.
   const waitModelUi = async(match,label)=>{
    let observed=null;
    for(let n=0;n<120;++n){
     observed=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],card=document.querySelector('#drone-instances-container [data-drone="0"]');const modelSel=card?.querySelector('[data-drone-select="model"]');const prst=card?.querySelector('[data-drone-preset]');const activePanel=card?.querySelector('[data-drone-panel]:not([hidden])');const groups=prst?[...prst.querySelectorAll('optgroup')].map(g=>({label:g.label,options:[...g.querySelectorAll('option')].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled}))})):[];return {model:Number(d.params.model),datasetModel:card?.dataset.droneModel??null,label:card?.querySelector('[data-drone-model-label]')?.textContent??null,modelValue:modelSel?.value??null,modelOptions:modelSel?[...modelSel.options].map(o=>o.textContent):[],modelSelectCount:card?card.querySelectorAll('[data-drone-select="model"]').length:0,panel:activePanel?Number(activePanel.dataset.dronePanel):null,panelVisible:!!activePanel&&activePanel.getBoundingClientRect().height>0,panels:card?[...card.querySelectorAll('[data-drone-panel]')].map(p=>({id:Number(p.dataset.dronePanel),hidden:p.hidden,height:p.getBoundingClientRect().height})):[],panelKeys:activePanel?[...activePanel.querySelectorAll('[data-drone-param],[data-drone-select]')].map(e=>e.dataset.droneParam||e.dataset.droneSelect):[],panelParams:activePanel?[...activePanel.querySelectorAll('[data-drone-param]')].map(e=>({key:e.dataset.droneParam,value:Number(e.value)})):[],groups,prstValue:prst?.value??null,synthPreset:d.synthPreset,params:d.params,steps:d.steps,chain:d.chain,userPresets:s.droneUserPresets||[]};})()`);
     if(match(observed))return observed;
     await delay(50);
    }
    assert.fail('Timed out: '+label+' '+JSON.stringify(observed));
   };
   const setMainModel=async value=>evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-select="model"]');s.value=${JSON.stringify(String(value))};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   const selectMainPreset=async value=>evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');if(![...s.options].some(o=>o.value===${JSON.stringify(value)}&&!o.disabled))throw Error('missing preset option '+${JSON.stringify(value)});s.value=${JSON.stringify(value)};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   const initialModelUi=await waitModelUi(x=>x.model===0&&x.panel===0&&x.panelVisible&&x.groups.length===5,'initial analog model UI');
   assert.deepEqual(initialModelUi.modelOptions,['Analog','Kick','Snare','Metal','Texture','Natural'],'single MODEL dropdown exposes exact model choices');
   assert.equal(initialModelUi.modelSelectCount,1,'exactly one MODEL dropdown per drone card');
   assert.equal(initialModelUi.modelValue,'0');
   assert.deepEqual(initialModelUi.groups.map(g=>g.label),['Ambient/Drone','Rhythm/Perc','Bass/Lead','FX/Other','User/Other'],'analog PRST renders exact reference group order then populated User/Other');
   assert.deepEqual(initialModelUi.groups.slice(0,4).map(g=>g.options.length),[7,11,4,1],'analog menu group membership counts are exact');
   assert(initialModelUi.groups[1].options.some(o=>o.value==='Dark Kick')&&!initialModelUi.groups.slice(0,4).some(g=>g.options.some(o=>o.value==='Sub Kick')),'Dark Kick stays under Analog Rhythm/Perc while model presets are filtered out');
   assert(initialModelUi.panels.every(p=>p.id===0?!p.hidden&&p.height>0:p.hidden&&p.height===0),'only Analog controls are visible in Analog');
   const modelCases=[
    {id:1,name:'Kick',group:'Kick',preset:'Sub Kick',param:'pitchAmount',value:'40'},
    {id:2,name:'Snare',group:'Snare',preset:'Noise Snare',param:'noiseMix',value:'0.85'},
    {id:3,name:'Metal',group:'Metal',preset:'Anvil Strike',param:'ampDecay',value:'0.42'},
    {id:4,name:'Texture',group:'Texture',preset:'Granular Storm',param:'textureMorph',value:'0.58'},
    {id:5,name:'Natural',group:'Natural',preset:'Hand Drum',param:'modal',value:'0.5'}];
   const beforeModelUiSteps=JSON.stringify(initialModelUi.steps),beforeModelUiChain=JSON.stringify(initialModelUi.chain);
   for(const item of modelCases){
    await setMainModel(item.id);
    let state=await waitModelUi(x=>x.model===item.id&&x.datasetModel===String(item.id)&&x.panel===item.id&&x.panelVisible&&x.label===item.name&&x.groups.length===1&&x.groups[0].label===item.group,'model '+item.name+' controls');
    assert.equal(state.modelValue,String(item.id));
    assert(state.panels.every(p=>p.id===item.id?!p.hidden&&p.height>0:p.hidden&&p.height===0),'only '+item.name+' applicable controls are visible');
    assert(state.groups[0].options.some(o=>o.value===item.preset&&!o.disabled),item.name+' preset menu lists '+item.preset);
    assert(!state.groups[0].options.some(o=>o.value==='Init')&&!state.groups[0].options.some(o=>o.value==='Broken Circuit'),item.name+' menu filters out analog presets');
    if(item.id===2)assert(state.panelKeys.includes('noiseMix')&&state.panelKeys.includes('modal')&&!state.panelKeys.includes('cutoff')&&!state.panelKeys.includes('lfoRate'),'Snare shows only body/noise controls');
    if(item.id===4)assert(state.panelKeys.includes('textureMorph')&&state.panelKeys.includes('textureMotion')&&state.panelKeys.includes('textureGrain')&&!state.panelKeys.includes('cutoff'),'Texture shows morph/motion/grain and hides inapplicable controls');
    if(item.id===5)assert(state.panelKeys.includes('strike')&&state.panelKeys.includes('modal')&&state.panelKeys.includes('noiseMix')&&state.panelKeys.includes('noiseType')&&!state.panelKeys.includes('textureMorph')&&!state.panelKeys.includes('cutoff')&&!state.panelKeys.includes('attack'),'Natural reuses existing percussion controls and hides inapplicable controls');
    await selectMainPreset(item.preset);
    state=await waitModelUi(x=>x.model===item.id&&x.synthPreset===item.preset&&x.prstValue===item.preset&&Math.abs(Number(x.params[item.param])-Number(item.value))<1e-5&&x.panel===item.id&&Math.abs((x.panelParams.find(p=>p.key===item.param)?.value??NaN)-Number(item.value))<1e-5,'model preset '+item.preset);
    assert.equal(JSON.stringify(state.steps),beforeModelUiSteps,'model preset recall preserves notes');
    assert.equal(JSON.stringify(state.chain),beforeModelUiChain,'model preset recall preserves FX chain');
    const activeValue=await evaluate(`(()=>{const p=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-panel="${item.id}"] [data-drone-param="${item.param}"]');return p?Number(p.value):null;})()`);
    assert(Math.abs(activeValue-Number(item.value))<1e-5,item.name+' active panel slider follows native value');
   }
   // Rapid model dropdown edits dispatch in order and settle on the last model.
   await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-select="model"]');s.value='3';s.dispatchEvent(new Event('change',{bubbles:true}));s.value='4';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   await waitModelUi(x=>x.model===4&&x.panel===4&&x.panelVisible,'rapid model edits settle on Texture');
   // Model-specific user sound save, rename and recall through the existing buttons.
   await evaluate(`(()=>{const el=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-panel="4"] [data-drone-param="textureMorph"]');el.value='0.66';el.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   const textureMutation=await waitModelUi(x=>Math.abs(Number(x.params.textureMorph)-0.66)<1e-5,'texture user preset fixture mutation');
   const smokeModelUserStore='SMOKE MODEL STORE '+Date.now().toString(36)+Math.random().toString(36).slice(2,5);
   const smokeModelUserRenamed=smokeModelUserStore+' R';
   lastDialog=null;dialogQueue.push({accept:true,promptText:smokeModelUserStore});
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset-save]').click()`);
   let savedModelUser=await waitModelUi(x=>x.userPresets.some(p=>p.name===smokeModelUserStore&&Number(p.model)===4)&&x.synthPreset===smokeModelUserStore&&x.prstValue===smokeModelUserStore&&x.groups.length===2&&x.groups[1].label==='User/Other'&&x.groups[1].options.some(o=>o.value===smokeModelUserStore&&!o.disabled),'model user preset save');
   assert(savedModelUser.groups[1].label==='User/Other'&&savedModelUser.groups[0].label==='Texture','Texture model menu shows Texture factory group then User/Other');
   const savedModelUserId=Number(savedModelUser.userPresets.find(p=>p.name===smokeModelUserStore).id);
   lastDialog=null;dialogQueue.push({accept:true,promptText:smokeModelUserRenamed});
   await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset-rename]').click()`);
   const renamedModelUser=await waitModelUi(x=>x.userPresets.some(p=>Number(p.id)===savedModelUserId&&p.name===smokeModelUserRenamed&&Number(p.model)===4)&&!x.userPresets.some(p=>p.name===smokeModelUserStore)&&x.synthPreset===smokeModelUserRenamed&&x.prstValue===smokeModelUserRenamed,'model user preset rename');
   assert(lastDialog&&lastDialog.type==='prompt'&&lastDialog.message.includes('Rename Drone Preset'),'RENAME uses the shared native prompt path');
   assert(renamedModelUser.groups[1].options.some(o=>o.value===smokeModelUserRenamed&&!o.disabled),'renamed model user preset stays selectable under User/Other');
   await setMainModel(0);
   let analogAfterModel=await waitModelUi(x=>x.model===0&&x.panel===0&&x.panelVisible&&x.groups.length===5,'switch back to Analog model');
   assert(!analogAfterModel.groups.some(g=>g.options.some(o=>o.value===smokeModelUserRenamed)),'Analog menu filters out Texture user presets');
   await setMainModel(4);
   await waitModelUi(x=>x.model===4&&x.panel===4,'return to Texture model');
   await evaluate(`(()=>{const el=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-panel="4"] [data-drone-param="textureMorph"]');el.value='0.33';el.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   await waitModelUi(x=>Math.abs(Number(x.params.textureMorph)-0.33)<1e-5,'texture mutation before model user recall');
   await selectMainPreset(smokeModelUserRenamed);
   const recalledModelUser=await waitModelUi(x=>x.model===4&&x.synthPreset===smokeModelUserRenamed&&Math.abs(Number(x.params.textureMorph)-0.66)<1e-5&&x.panel===4,'model user preset recall restores model and sound');
   assert(Math.abs(Number(recalledModelUser.steps[0]??0)-Number(JSON.parse(beforeModelUiSteps)[0]))<1e-9&&JSON.stringify(recalledModelUser.chain)===beforeModelUiChain,'model user preset recall preserves notes and FX');
   // Compact LIVE card: instant model-aware preset recall and exactly three
   // relevant controls; it has no duplicate model selector/buttons.
   await evaluate(`document.querySelectorAll('.main-tab-btn')[3].click()`);
   for(let n=0;n<80;++n){if(await evaluate(`document.getElementById('ws-live')?.classList.contains('active')`))break;await delay(50);}
   let liveDroneUi=null;
   for(let n=0;n<120;++n){
    liveDroneUi=await evaluate(`(()=>{const card=document.getElementById('live-drone-inst-0');if(!card)return null;const preset=card.querySelector('[data-live-drone-preset]');const controls=[...card.querySelectorAll('[data-live-drone-param]')].map(e=>e.dataset.liveDroneParam);const groups=preset?[...preset.querySelectorAll('optgroup')].map(g=>g.label):[];return {presetPresent:!!preset,presetValue:preset?.value??null,groups,hasRenamed:[...preset?.options||[]].some(o=>o.value===${JSON.stringify(smokeModelUserRenamed)}&&!o.disabled),selects:card.querySelectorAll('select').length,modelSelects:card.querySelectorAll('[data-drone-select="model"]').length,controls,model:card.querySelector('[data-live-drone-model]')?.textContent??null,cardHeight:card.getBoundingClientRect().height};})()`);
    if(liveDroneUi&&liveDroneUi.presetPresent&&JSON.stringify(liveDroneUi.controls)===JSON.stringify(['textureMorph','textureMotion','textureGrain'])&&liveDroneUi.groups.includes('Texture')&&liveDroneUi.groups.includes('User/Other'))break;
    await delay(50);
   }
   assert(liveDroneUi&&liveDroneUi.presetPresent&&liveDroneUi.selects===1&&liveDroneUi.modelSelects===0,'LIVE drone has one compact preset selector and no duplicate model controls: '+JSON.stringify(liveDroneUi));
   assert.deepEqual(liveDroneUi.groups,['Ambient/Drone','Rhythm/Perc','Bass/Lead','FX/Other','Kick','Snare','Metal','Texture','Natural','User/Other'],'LIVE preset selector offers every model and user group in order');
   assert(!!liveDroneUi.hasRenamed,'LIVE preset selector exposes renamed model user presets for instant recall');
   assert.deepEqual(liveDroneUi.controls,['textureMorph','textureMotion','textureGrain'],'LIVE shows three Texture performance controls');
   assert.equal(liveDroneUi.model,'Texture');assert(liveDroneUi.cardHeight>=100,'LIVE drone card remains compact but fully visible');
   await evaluate(`(()=>{const s=document.querySelector('#live-drone-inst-0 [data-live-drone-preset]');s.value='Hand Drum';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let liveNatural=null;
   for(let n=0;n<120;++n){
    liveNatural=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const card=document.getElementById('live-drone-inst-0');return {model:Number(s.drones[0].params.model),preset:s.drones[0].synthPreset,controls:[...card.querySelectorAll('[data-live-drone-param]')].map(e=>e.dataset.liveDroneParam),modelLabel:card.querySelector('[data-live-drone-model]')?.textContent??null,presetValue:card.querySelector('[data-live-drone-preset]')?.value??null};})()`);
    if(liveNatural.model===5&&liveNatural.preset==='Hand Drum'&&JSON.stringify(liveNatural.controls)===JSON.stringify(['strike','tone','modal'])&&liveNatural.modelLabel==='Natural'&&liveNatural.presetValue==='Hand Drum')break;
    await delay(50);
   }
   assert.equal(liveNatural?.model,5,'LIVE preset recall switches to the shared Natural model');
   assert.deepEqual(liveNatural?.controls,['strike','tone','modal'],'LIVE compact controls expose the Natural performance controls');
   assert.equal(liveNatural?.modelLabel,'Natural','LIVE label reports the Natural model');
   await evaluate(`(()=>{const s=document.querySelector('#live-drone-inst-0 [data-live-drone-preset]');s.value='Sub Kick';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let liveKick=null;
   for(let n=0;n<120;++n){
    liveKick=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const card=document.getElementById('live-drone-inst-0');return {model:Number(s.drones[0].params.model),preset:s.drones[0].synthPreset,controls:[...card.querySelectorAll('[data-live-drone-param]')].map(e=>e.dataset.liveDroneParam),modelLabel:card.querySelector('[data-live-drone-model]')?.textContent??null,presetValue:card.querySelector('[data-live-drone-preset]')?.value??null};})()`);
    if(liveKick.model===1&&liveKick.preset==='Sub Kick'&&JSON.stringify(liveKick.controls)===JSON.stringify(['strike','pitchAmount','ampDecay'])&&liveKick.modelLabel==='Kick'&&liveKick.presetValue==='Sub Kick')break;
    await delay(50);
   }
   assert.equal(liveKick.model,1,'LIVE preset recall switches the shared native model');assert.equal(liveKick.preset,'Sub Kick');
   assert.deepEqual(liveKick.controls,['strike','pitchAmount','ampDecay'],'LIVE controls update to the recalled drum model');
   await evaluate(`(()=>{const el=document.querySelector('#live-drone-inst-0 [data-live-drone-param="strike"]');el.value='0.77';el.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   let liveStrike=null;
   for(let n=0;n<80;++n){liveStrike=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {model:Number(s.drones[0].params.model),strike:Number(s.drones[0].params.strike)};})()`);if(liveStrike.model===1&&Math.abs(liveStrike.strike-0.77)<1e-5)break;await delay(50);}
   assert(Math.abs(liveStrike.strike-0.77)<1e-5,'LIVE performance control reaches the shared native drone parameter');
   let strikeSynced=null;
   for(let n=0;n<80;++n){
    strikeSynced=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const card=document.querySelector('#drone-instances-container [data-drone="0"]');return {native:Number(s.droneParamRevisions[0]),browser:Number(card?.dataset.droneParamRevision)};})()`);
    if(strikeSynced.browser===strikeSynced.native)break;
    await delay(50);
   }
   assert.equal(strikeSynced.browser,strikeSynced.native,'browser snapshot catches up before LIVE analog preset recall');
   // Selecting an Analog factory preset from the LIVE selector while the drone
   // is in a non-Analog model must switch the shared model, MODEL dropdown,
   // model label, visible panel and compact LIVE controls back to Analog.
   await evaluate(`(()=>{const s=document.querySelector('#live-drone-inst-0 [data-live-drone-preset]');if(![...s.options].some(o=>o.value==='Broken Circuit'&&!o.disabled))throw Error('LIVE preset selector lacks Analog Broken Circuit');s.value='Broken Circuit';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
   let liveAnalog=null;
   for(let n=0;n<120;++n){
    liveAnalog=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const d=s.drones[0],live=document.getElementById('live-drone-inst-0'),card=document.querySelector('#drone-instances-container [data-drone="0"]');const panel0=card?.querySelector('[data-drone-panel="0"]');const modelSel=card?.querySelector('[data-drone-select="model"]');return {model:Number(d.params.model),preset:d.synthPreset,envMod:Number(d.params.envMod),lfoRate:Number(d.params.lfoRate),liveModel:live?.querySelector('[data-live-drone-model]')?.textContent??null,liveControls:live?[...live.querySelectorAll('[data-live-drone-param]')].map(e=>e.dataset.liveDroneParam):[],liveControlValues:live?Object.fromEntries([...live.querySelectorAll('[data-live-drone-param]')].map(e=>[e.dataset.liveDroneParam,Number(e.value)])):{},livePreset:live?.querySelector('[data-live-drone-preset]')?.value??null,mainModel:modelSel?.value??null,mainLabel:card?.querySelector('[data-drone-model-label]')?.textContent??null,mainDatasetModel:card?.dataset.droneModel??null,panel0Hidden:panel0?panel0.hidden:null,panel0Display:panel0?.style.display??null,otherPanelsHidden:card?[...card.querySelectorAll('[data-drone-panel]')].filter(p=>p.dataset.dronePanel!=='0').every(p=>p.hidden&&p.style.display==='none'):null,mainPreset:card?.querySelector('[data-drone-preset]')?.value??null};})()`);
    if(liveAnalog.model===0&&liveAnalog.preset==='Broken Circuit'&&Math.abs(liveAnalog.envMod+1000)<1e-6&&Math.abs(liveAnalog.lfoRate-45)<1e-6&&liveAnalog.liveModel==='Analog'&&JSON.stringify(liveAnalog.liveControls)===JSON.stringify(['cutoff','res','drive'])&&Math.abs(liveAnalog.liveControlValues.cutoff-1400)<1e-5&&liveAnalog.livePreset==='Broken Circuit'&&liveAnalog.mainModel==='0'&&liveAnalog.mainLabel==='Analog'&&liveAnalog.mainDatasetModel==='0'&&liveAnalog.panel0Hidden===false&&liveAnalog.panel0Display===''&&liveAnalog.otherPanelsHidden===true&&liveAnalog.mainPreset==='Broken Circuit')break;
    await delay(50);
   }
   assert.equal(liveAnalog.model,0,'LIVE Analog factory preset recall from non-Analog model resets native model: '+JSON.stringify(liveAnalog));
   assert.equal(liveAnalog.preset,'Broken Circuit','LIVE Analog factory preset recall records the exact preset');
   assert(Math.abs(liveAnalog.envMod+1000)<1e-6&&Math.abs(liveAnalog.lfoRate-45)<1e-6,'LIVE Analog factory preset recall applies expected analog parameters');
   assert.equal(liveAnalog.liveModel,'Analog','LIVE card model label switches to Analog');
   assert.deepEqual(liveAnalog.liveControls,['cutoff','res','drive'],'LIVE compact controls switch to the Analog performance controls');
   assert.equal(liveAnalog.livePreset,'Broken Circuit','LIVE preset selector shows the accepted Analog preset');
   assert.equal(liveAnalog.mainModel,'0','main MODEL dropdown switches to Analog');
   assert.equal(liveAnalog.mainLabel,'Analog','main model label switches to Analog');
   assert.equal(liveAnalog.mainDatasetModel,'0','drone card model metadata switches to Analog');
   assert(liveAnalog.panel0Hidden===false&&liveAnalog.panel0Display===''&&liveAnalog.otherPanelsHidden,'main card makes only the Analog panel active');
   assert.equal(liveAnalog.mainPreset,'Broken Circuit','main PRST selector follows the LIVE Analog recall');
   // Cleanup: delete temporary model user preset and restore Analog state used
   // by the reload regression below.
   assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'drone',action:'userPresetDelete',presetId:${savedModelUserId},expectedLibraryRevision:s.droneUserPresetRevision,generation:s.generation,expiresAt:Date.now()+3000});})()`)).ok,'temporary model user preset cleaned up');
   await setMainModel(0);
   await evaluate(`document.querySelectorAll('.main-tab-btn')[1].click()`);
   for(let n=0;n<80;++n){if(await evaluate(`document.getElementById('ws-drone')?.classList.contains('active')`))break;await delay(50);}
   const restoredAnalogUi=await waitModelUi(x=>x.model===0&&x.panel===0&&x.panelVisible&&x.modelValue==='0'&&x.label==='Analog'&&x.panels.every(p=>p.id===0?!p.hidden&&p.height>0:p.hidden&&p.height===0),'restore Analog model for reload regression');
   assert.equal(restoredAnalogUi.synthPreset,'Broken Circuit','returning to drone workspace keeps the LIVE-recalled Analog preset');
   assert.equal(restoredAnalogUi.modelValue,'0','MODEL dropdown remains Analog after returning to the workspace');
   assert.equal(restoredAnalogUi.panel,0,'Analog panel is visible in the active drone workspace');
   await selectMainPreset('Broken Circuit');
   await waitModelUi(x=>x.model===0&&x.synthPreset==='Broken Circuit','restore Broken Circuit factory preset');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'param',id:0,key:'drive',value:42})`)).ok,'restore drive fixture');
   assert((await evaluate(`AionNative.request({operation:'drone',action:'param',id:0,key:'pan',value:0.4})`)).ok,'restore pan fixture');
   await waitModelUi(x=>Math.abs(Number(x.params.drive)-42)<1e-5&&Math.abs(Number(x.params.pan)-0.4)<1e-5,'restored analog fixtures');
  }
 // Dedicated manual page: real WebView2 pointer/keyboard open, language tabs and return.
 {
  const manualStateExpression = `(s)=>({tracks:s.tracks.map(t=>[t.state,t.length,t.waveformId,t.undoCount,t.redoCount,t.muted,t.solo,t.name,t.signalChain]),drones:(s.drones||[]).map(d=>[d.id,d.state,d.name,d.signalChain,d.muted,d.solo]),samplers:(s.samplers||[]).map(x=>[x.id,x.state,x.hasClip,x.clipId,x.name,x.signalChain]),generation:s.generation,audioReady:s.audioReady,lastRequestId:s.lastRequestId,frame:s.frame})`;
  const beforeManual=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const summarize=${manualStateExpression};return {...summarize(s),activeWorkspace:document.querySelector('.workspace-panel.active')?.id||''};})()`);
  assert.equal(beforeManual.activeWorkspace,'ws-drone','manual-page fixture opens from the non-default drone workspace');
  await evaluate(`document.documentElement.style.scrollBehavior='auto'`);
  const openRect=await evaluate(`(()=>{const b=document.getElementById('native-manual-open');b.scrollIntoView({block:'center',behavior:'instant'});const r=b.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,hit:b.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),disabled:!!b.disabled};})()`);
  assert(!openRect.disabled&&openRect.hit,'header ? button is hit-testable: '+JSON.stringify(openRect));
  const clickAt=async(x,y)=>{await call('Input.dispatchMouseEvent',{type:'mouseMoved',x,y});await call('Input.dispatchMouseEvent',{type:'mousePressed',x,y,button:'left',clickCount:1});await delay(20);await call('Input.dispatchMouseEvent',{type:'mouseReleased',x,y,button:'left',clickCount:1});};
  await clickAt(openRect.x,openRect.y);
  for(let n=0;n<80;++n){if(await evaluate(`document.body.classList.contains('aion-manual-page-open')&&!document.getElementById('native-manual-page').hidden&&document.getElementById('manual-en').getBoundingClientRect().height>0&&document.getElementById('main').getBoundingClientRect().height===0`))break;await delay(50);}
  const openedManual=await evaluate(`(()=>{const page=document.getElementById('native-manual-page');return {open:document.body.classList.contains('aion-manual-page-open'),hidden:page.hidden,en:document.getElementById('manual-en').getBoundingClientRect().height>0,es:document.getElementById('manual-es').getBoundingClientRect().height>0,pt:document.getElementById('manual-pt').getBoundingClientRect().height>0,perfHidden:document.getElementById('main').getBoundingClientRect().height===0,activeId:document.activeElement?.id||'',expanded:document.getElementById('native-manual-open').getAttribute('aria-expanded')};})()`);
  assert(openedManual.open&&!openedManual.hidden&&openedManual.en&&!openedManual.es&&!openedManual.pt&&openedManual.perfHidden&&openedManual.expanded==='true','header ? opens dedicated manual page and hides performance content: '+JSON.stringify(openedManual));
  assert.equal(openedManual.activeId,'native-manual-back','opening manual page focuses return navigation');
  const tabRect=await evaluate(`(()=>{const b=document.querySelectorAll('.manual-tab-btn')[1],r=b.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,hit:b.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),disabled:!!b.disabled};})()`);
  assert(!tabRect.disabled&&tabRect.hit,'Spanish manual tab is hit-testable: '+JSON.stringify(tabRect));
  await clickAt(tabRect.x,tabRect.y);
  for(let n=0;n<60;++n){if(await evaluate(`document.getElementById('manual-es')?.classList.contains('active')&&document.getElementById('manual-es').getBoundingClientRect().height>0&&!document.getElementById('manual-en').getBoundingClientRect().height`))break;await delay(50);}
  const spanish=await evaluate(`({active:document.getElementById('manual-es').classList.contains('active'),visible:document.getElementById('manual-es').getBoundingClientRect().height>0,text:document.getElementById('manual-es').textContent.includes('Manual Completo'),hotkeys:!!document.getElementById('manual-hotkeys-list-es')})`);
  assert(spanish.active&&spanish.visible&&spanish.text&&spanish.hotkeys,'pointer language tab shows Spanish manual without hiding content: '+JSON.stringify(spanish));
  assert.equal(await evaluate(`(()=>{const b=document.querySelectorAll('.manual-tab-btn')[2];b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Portuguese manual tab');
  await call('Input.dispatchKeyEvent',{type:'keyDown',key:' ',code:'Space',windowsVirtualKeyCode:32,text:' '});await call('Input.dispatchKeyEvent',{type:'keyUp',key:' ',code:'Space',windowsVirtualKeyCode:32});
  for(let n=0;n<60;++n){if(await evaluate(`document.getElementById('manual-pt')?.classList.contains('active')&&document.getElementById('manual-pt').getBoundingClientRect().height>0`))break;await delay(50);}
  assert(await evaluate(`document.getElementById('manual-pt').classList.contains('active')&&document.getElementById('manual-pt').getBoundingClientRect().height>0&&document.getElementById('manual-pt').textContent.includes('Manual Completo')&&!!document.getElementById('manual-hotkeys-list-pt')`),'keyboard Space activates Portuguese manual tab');
  await evaluate(`document.querySelectorAll('.manual-tab-btn')[0].click()`);
  for(let n=0;n<60;++n){if(await evaluate(`document.getElementById('manual-en')?.classList.contains('active')`))break;await delay(50);}
  const backRect=await evaluate(`(()=>{const b=document.getElementById('native-manual-back'),r=b.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,hit:b.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)),disabled:!!b.disabled};})()`);
  assert(!backRect.disabled&&backRect.hit,'return button is hit-testable: '+JSON.stringify(backRect));
  await clickAt(backRect.x,backRect.y);
  for(let n=0;n<80;++n){if(await evaluate(`!document.body.classList.contains('aion-manual-page-open')&&document.getElementById('native-manual-page').hidden&&document.getElementById('main').getBoundingClientRect().height>0`))break;await delay(50);}
  const returnedManual=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const summarize=${manualStateExpression};return {...summarize(s),open:document.body.classList.contains('aion-manual-page-open'),hidden:document.getElementById('native-manual-page').hidden,perfVisible:document.getElementById('main').getBoundingClientRect().height>0,expanded:document.getElementById('native-manual-open').getAttribute('aria-expanded'),activeWorkspace:document.querySelector('.workspace-panel.active')?.id||''};})()`);
  assert(!returnedManual.open&&returnedManual.hidden&&returnedManual.perfVisible&&returnedManual.expanded==='false','return navigation restores performance view: '+JSON.stringify(returnedManual));
  assert.equal(returnedManual.activeWorkspace,beforeManual.activeWorkspace,'return restores the prior workspace view');
  assert.equal(JSON.stringify(returnedManual.tracks),JSON.stringify(beforeManual.tracks),'return preserves loop state');
  assert.equal(JSON.stringify(returnedManual.drones),JSON.stringify(beforeManual.drones),'return preserves drone state');
  assert.equal(JSON.stringify(returnedManual.samplers),JSON.stringify(beforeManual.samplers),'return preserves sampler state');
  assert.equal(returnedManual.generation,beforeManual.generation,'manual navigation changes no audio generation');assert.equal(returnedManual.audioReady,beforeManual.audioReady);assert.equal(returnedManual.lastRequestId,beforeManual.lastRequestId,'manual navigation dispatches no transport command');
  if(beforeManual.audioReady)assert(returnedManual.frame>beforeManual.frame,'audio continues while manual page is open');
  await evaluate(`document.querySelectorAll('.main-tab-btn')[0].click()`);
  assert(await evaluate(`document.getElementById('ws-loops').classList.contains('active')`),'fixture switches to the loops workspace for the remaining checks');
  await evaluate(`document.getElementById('autoPlayAfterRecord').click()`);
 }
 assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).autoPlayAfterRecord,!snapshot.autoPlayAfterRecord);
 await evaluate(`document.getElementById('autoPlayAfterRecord').click()`);
 if(snapshot.audioReady){
   await evaluate(`document.getElementById('loop-vol-slider-0').value='0.6';document.getElementById('loop-vol-slider-0').dispatchEvent(new Event('input'));document.getElementById('loop-vol-slider-0').value='0.7';document.getElementById('loop-vol-slider-0').dispatchEvent(new Event('input'));`);
   let edited;
   for(let n=0;n<60;++n){edited=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(edited.tracks[0].volume-0.7)<0.001)break;await delay(50);}
   assert(Math.abs(edited.tracks[0].volume-0.7)<0.001,'Final coalesced slider value reaches audio owner');
   await evaluate(`document.getElementById('loop-vol-slider-0').value='1';document.getElementById('loop-vol-slider-0').dispatchEvent(new Event('input'));`);
   for(let n=0;n<60;++n){edited=await evaluate(`AionNative.request({operation:'snapshot'})`);if(edited.tracks[0].volume===1)break;await delay(50);}
   for(let n=0;n<60;++n){if(await evaluate(`![...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='SOLO').disabled`))break;await delay(50);}
   for(const [name,value,field] of [['pan',10,'pan'],['speed',0.5,'playbackRate'],['pan',5,'pan'],['speed',1,'playbackRate']]){
     await evaluate(`document.getElementById('loop-${name}-slider-0').value='${value}';document.getElementById('loop-${name}-slider-0').dispatchEvent(new Event('input'))`);
     let changed;
     for(let n=0;n<60;++n){changed=await evaluate(`AionNative.request({operation:'snapshot'})`);if(changed.tracks[0][field]===value)break;await delay(50);}
     assert.equal(changed.tracks[0][field],value,'Original '+name+' slider reaches audio owner');
   }
   for(let n=0;n<60;++n){if(await evaluate(`![...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='SOLO').disabled`))break;await delay(50);}
   await evaluate(`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='SOLO').click()`);
   for(let n=0;n<60;++n){edited=await evaluate(`AionNative.request({operation:'snapshot'})`);if(edited.tracks[0].solo)break;await delay(50);}
   assert(edited.tracks[0].solo,'Original SOLO reaches native engine');
   await delay(100);
   for(let n=0;n<60;++n){if(await evaluate(`![...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='SOLO').disabled`))break;await delay(50);}
   await evaluate(`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='SOLO').click()`);
   for(let n=0;n<60;++n){edited=await evaluate(`AionNative.request({operation:'snapshot'})`);if(!edited.tracks[0].solo)break;await delay(50);}
   assert(!edited.tracks[0].solo,'Original SOLO toggles off');
 }

 if(snapshot.audioReady){
   // Original Rvers checkbox changes requested direction even before a take exists.
   const beforeReverse=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.getElementById('loop-0-reverse').click()`);
   let reverseAck;
   for(let n=0;n<60;++n){reverseAck=await evaluate(`AionNative.request({operation:'snapshot'})`);if(reverseAck.lastRequestId>beforeReverse.lastRequestId&&reverseAck.tracks[0].reverse)break;await delay(50);}
   assert(reverseAck.tracks[0].reverse&&!reverseAck.rejected,'Original Rvers reaches native owner');
   for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-0-reverse').checked`))break;await delay(50);}
   assert(await evaluate(`document.getElementById('loop-0-reverse').checked`),'Reverse checkbox reflects acknowledged native state');
   await evaluate(`document.getElementById('loop-0-reverse').click()`);
   for(let n=0;n<60;++n){reverseAck=await evaluate(`AionNative.request({operation:'snapshot'})`);if(!reverseAck.tracks[0].reverse)break;await delay(50);}
   assert(!reverseAck.tracks[0].reverse,'Original Rvers resets to forward');
   const invalidReverse=await evaluate(`AionNative.request({operation:'loop',action:'reverse',track:0,value:0.5,generation:${snapshot.generation},expiresAt:Date.now()+3000})`);
   assert(!invalidReverse.ok,'Reverse IPC rejects nonboolean values');
   // Two same-turn clicks used to lose the second gesture during RPC acknowledgement.
   await delay(150);
   const beforeBurst=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`(()=>{const mute=[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='MUTE');mute.click();mute.click();})()`);
   let afterBurst;
   for(let n=0;n<80;++n){afterBurst=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterBurst.lastRequestId>=beforeBurst.lastRequestId+2&&!afterBurst.tracks[0].muted)break;await delay(50);}
   assert(afterBurst.lastRequestId>=beforeBurst.lastRequestId+2&&!afterBurst.tracks[0].muted,'Both rapid MUTE gestures reach native audio in order');
   for(let n=0;n<60;++n){if(await evaluate(`![...document.querySelectorAll('#mod-menu button')].find(b=>b.textContent.trim()==='DEL ALL').disabled`))break;await delay(50);}
   const before=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`window.savedConfirm=window.confirm;window.confirmCalled=0;window.confirm=()=>{window.confirmCalled++;return false;};[...document.querySelectorAll('#mod-menu button')].find(b=>b.textContent.trim()==='DEL ALL').click();window.confirm=window.savedConfirm;delete window.savedConfirm;`);
   assert.equal(await evaluate(`window.confirmCalled`),1,'Original confirmation must be shown before cancellation');
   await evaluate(`delete window.confirmCalled`);
   await delay(150);
   const cancelled=await evaluate(`AionNative.request({operation:'snapshot'})`);assert.equal(cancelled.lastRequestId,before.lastRequestId,'DEL ALL cancellation must not send a command');
 }
 // Presentation-only saving fixture: no microphone capture or test PCM enters the app.
 await evaluate(`window.savedBackendEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks)message.result.tracks[0].state='finalizing';payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
 for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-action-0').textContent==='SAVING'`))break;await delay(50);}
 const saving=await evaluate(`({caption:document.getElementById('loop-action-0').textContent,disabled:document.getElementById('loop-action-0').disabled,undefined:document.getElementById('loopContainer').textContent.includes('undefined'),fixture:window.fixtureInstalled})`);
 assert(saving.caption==='SAVING'&&saving.disabled&&!saving.undefined,JSON.stringify(saving));
 await evaluate(`__JUCE__.backend.emitByBackend=window.savedBackendEmit;delete window.savedBackendEmit`);
 for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-action-0').textContent==='RECORD'`))break;await delay(50);}
 assert(await evaluate(`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='NORM').disabled`),'Empty loop normalization stays disabled');
 if(snapshot.audioReady){
   // Present a clip only in snapshots to verify binding/IPC; the real core remains empty.
   await evaluate(`window.savedBackendEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks){message.result.tracks[0].state='playing';message.result.tracks[0].length=512;}payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
   for(let n=0;n<40;++n){if(await evaluate(`![...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='NORM').disabled`))break;await delay(50);}
   const beforeNorm=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='NORM').click()`);
   let normAck;
   for(let n=0;n<40;++n){normAck=await evaluate(`AionNative.request({operation:'snapshot'})`);if(normAck.lastRequestId>beforeNorm.lastRequestId)break;await delay(50);}
   assert(normAck.lastRequestId>beforeNorm.lastRequestId&&normAck.rejected,'NORM binding reaches audio owner, which rejects the fixture-only clip');
   assert.equal(typeof normAck.inputAvailable,'boolean','Native backend reports input routing availability');
   for(const gesture of [`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='MULT').click()`,`document.dispatchEvent(new KeyboardEvent('keydown',{code:'Backslash',key:String.fromCharCode(92),bubbles:true}))`]){
     for(let n=0;n<40;++n){if(await evaluate(`![...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='MULT').disabled`))break;await delay(50);}
     const before=await evaluate(`AionNative.request({operation:'snapshot'})`);await evaluate(gesture);let ack;
     for(let n=0;n<40;++n){ack=await evaluate(`AionNative.request({operation:'snapshot'})`);if(ack.lastRequestId>before.lastRequestId)break;await delay(50);}
     assert(ack.lastRequestId>before.lastRequestId&&ack.rejected,'MULT button/shortcut reaches audio owner, which rejects a snapshot-only clip');
   }
   await evaluate(`__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks){message.result.tracks[0].state='multiplying';message.result.tracks[0].length=512;}payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
   for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-action-0').textContent==='FINISH'&&document.body.classList.contains('is-multiplying')`))break;await delay(50);}
   assert(await evaluate(`document.getElementById('loop-action-0').textContent==='FINISH'&&!document.getElementById('loop-action-0').disabled&&document.getElementById('loop-state-symbol-0').textContent==='(M)'&&document.getElementById('loop-speed-slider-0').disabled&&[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='RTRG').disabled&&![...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='MULT').disabled`),'Original Multiply state/FINISH/speed presentation');

   await evaluate(`__JUCE__.backend.emitByBackend=window.savedBackendEmit;delete window.savedBackendEmit`);
 }
 if(snapshot.audioReady){
   // These snapshots verify presentation/routing only; no microphone recording.
   await evaluate(`window.savedBackendEmit=__JUCE__.backend.emitByBackend;window.transportFixture='armed';__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks){Object.assign(message.result.tracks[0],{state:window.transportFixture,length:window.transportFixture==='armed'?0:512,scheduledFrame:message.result.syncFrame+message.result.sampleRate});if(typeof window.transportAudioReady==='boolean')message.result.audioReady=window.transportAudioReady;}payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
   for(const state of ['armed','queued','stopping']){
     await evaluate(`window.transportFixture='${state}'`);
     const caption=state==='stopping'?'STOP NOW':'CANCEL';
     for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-action-0').textContent==='${caption}'`))break;await delay(50);}
     assert(await evaluate(`document.getElementById('loop-action-0').textContent==='${caption}'&&!document.getElementById('loop-action-0').disabled`),'Original '+state+' main control caption');
   }
   await evaluate(`window.transportFixture='armed';document.getElementById('loop-action-0').scrollIntoView({behavior:'instant',block:'center'})`);await delay(200);
   const rect=await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`);
   await evaluate(`window.pointerTrace=[];window.tracePointer=e=>window.pointerTrace.push({type:e.type,target:e.target.id,id:e.pointerId,buttons:e.buttons,button:e.button,primary:e.isPrimary,at:performance.now()});window.oldPress=AionPerformance.prototype.press;AionPerformance.prototype.press=function(id,key){window.pointerTrace.push({type:'press',key,held:this.presses.has(key),state:this.actions.track(id)?.state});if(!window.testController){window.testController=this;window.oldAction=this.actions.action;window.oldHold=this.actions.hold;this.actions.action=id=>{window.pointerTrace.push({type:'action',state:this.actions.track(id)?.state});return window.oldAction(id);};this.actions.hold=(id,initialState,valid)=>{window.pointerTrace.push({type:'hold',state:this.actions.track(id)?.state,initialState});return window.oldHold(id,initialState,valid);};}return window.oldPress.call(this,id,key);};window.oldRelease=AionPerformance.prototype.release;AionPerformance.prototype.release=function(key,cancel){window.pointerTrace.push({type:'release',key,cancel:!!cancel});return window.oldRelease.call(this,key,cancel);};window.traceError=e=>window.pointerTrace.push({type:'error',message:e.message});window.addEventListener('error',window.traceError);for(const type of ['pointerdown','pointerup','pointercancel','lostpointercapture'])window.addEventListener(type,window.tracePointer,true);`);
   assert(await evaluate(`document.elementFromPoint(${rect.x},${rect.y})?.id==='loop-action-0'`),'Mouse cancel target is the visible main button');
   const beforeMouse=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1});
   let afterMouse;for(let n=0;n<80;++n){afterMouse=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterMouse.lastRequestId>beforeMouse.lastRequestId)break;await delay(50);}
   assert.equal(afterMouse.lastRequestId,beforeMouse.lastRequestId+1,'Mouse down/up/click sends exactly one cancel command: '+JSON.stringify(await evaluate(`({events:window.pointerTrace,status:document.getElementById('native-status').textContent,disabled:document.getElementById('loop-action-0').disabled,caption:document.getElementById('loop-action-0').textContent})`)));
   const beforeKey=afterMouse;
   await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{code:'Digit1',key:'1',bubbles:true}));document.dispatchEvent(new KeyboardEvent('keyup',{code:'Digit1',key:'1',bubbles:true}));`);
   let afterKey;for(let n=0;n<80;++n){afterKey=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterKey.lastRequestId>beforeKey.lastRequestId)break;await delay(50);}assert.equal(afterKey.lastRequestId,beforeKey.lastRequestId+1,'Keyboard and mouse use the same cancel route');
   await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{code:'Digit1',key:'1',bubbles:true}));document.dispatchEvent(new KeyboardEvent('keyup',{code:'Digit1',key:'1',bubbles:true}));`);
   let afterRepeat;for(let n=0;n<80;++n){afterRepeat=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterRepeat.lastRequestId>afterKey.lastRequestId)break;await delay(50);}assert.equal(afterRepeat.lastRequestId,afterKey.lastRequestId+1,'A released number key can be pressed again; no stranded key state');
   await evaluate(`window.transportFixture='playing'`);
   for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-action-0').textContent==='STOP'`))break;await delay(50);}
   Object.assign(rect,await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`));
   assert(await evaluate(`document.elementFromPoint(${rect.x},${rect.y})?.id==='loop-action-0'`),'Mouse hold target is the visible original main button');
   const beforeHold=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});await delay(800);
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1});await delay(250);
   let afterHold;for(let n=0;n<120;++n){afterHold=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterHold.lastRequestId>=beforeHold.lastRequestId+2)break;await delay(50);}assert.equal(afterHold.lastRequestId,beforeHold.lastRequestId+2,'Mouse hold sends short stop then immediate panic, with no release duplicate: '+JSON.stringify(await evaluate(`({events:window.pointerTrace,status:document.getElementById('native-status').textContent,disabled:document.getElementById('loop-action-0').disabled,caption:document.getElementById('loop-action-0').textContent})`)));
   await delay(200);assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,afterHold.lastRequestId,'Release never duplicates the held action');
   Object.assign(rect,await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`));
   const beforeTransientHold=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});
   await delay(120);
   const primaryPointer=await evaluate(`document.getElementById('loop-action-0')._capturedPointer`);
   assert(Number.isInteger(primaryPointer),'Main pointer press owns the captured pointer ID');
   await evaluate(`window.transportAudioReady=false`);
   await delay(250);
   assert(await evaluate(`!document.getElementById('loop-action-0').disabled&&window.testController.presses.size===1`),'Transient audio-unavailable refresh keeps active pointer capture and held timer');
   const secondaryPointer=primaryPointer+2;
   await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const init={pointerId:${secondaryPointer},isPrimary:false,pointerType:'touch',bubbles:true,cancelable:true,button:0,buttons:1};for(const type of ['pointerdown','pointerup','pointercancel','lostpointercapture'])main.dispatchEvent(new PointerEvent(type,init));})()`);
   await delay(250);
   const secondaryState=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');return {captured:main._capturedPointer,disabled:main.disabled,presses:[...window.testController.presses.keys()],events:window.pointerTrace.filter(e=>e.id===${secondaryPointer}).map(e=>e.type)};})()`);
   assert.equal(secondaryState.captured,primaryPointer,'Secondary pointer release/cancel/lostcapture never clears the primary captured pointer ID');
   assert.deepEqual(secondaryState.presses,[`pointer:${primaryPointer}`],'Secondary pointer events never release or duplicate the primary held action');
   assert(secondaryState.events.includes('pointerup')&&secondaryState.events.includes('pointercancel')&&secondaryState.events.includes('lostpointercapture'),'Secondary pointer release/cancel/lostcapture events reached the main button');
   assert(!secondaryState.disabled,'Transient audio-unavailable refresh with a stale secondary release keeps the captured main button enabled');
   await evaluate(`window.transportAudioReady=true`);
   await delay(430);
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1});await delay(250);
   let afterTransientHold;for(let n=0;n<120;++n){afterTransientHold=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterTransientHold.lastRequestId>=beforeTransientHold.lastRequestId+2)break;await delay(50);}assert.equal(afterTransientHold.lastRequestId,beforeTransientHold.lastRequestId+2,'Transient audio-unavailable refresh does not cancel the held short stop: '+JSON.stringify(await evaluate(`({events:window.pointerTrace,disabled:document.getElementById('loop-action-0').disabled,caption:document.getElementById('loop-action-0').textContent})`)));
   await delay(200);assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,afterTransientHold.lastRequestId,'Transient refresh release never duplicates the held action');
   await evaluate(`delete window.transportAudioReady`);
   const fallbackStart=await evaluate(`window.pointerTrace.length`);
   const beforeFallbackHold=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.getElementById('loop-action-0').setPointerCapture=function(){throw new Error('pointer capture unavailable');}`);
   assert(await evaluate(`document.elementFromPoint(${rect.x},${rect.y})?.id==='loop-action-0'`),'Fallback release target is the visible main button');
   await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});
   await delay(800);
   const fallbackPointer=await evaluate(`document.getElementById('loop-action-0')._capturedPointer`);
   assert(Number.isInteger(fallbackPointer),'Uncaptured primary main-button press still owns the pointer ID');
   const fallbackHeld=await evaluate(`(()=>{const events=window.pointerTrace.slice(${fallbackStart});return {presses:[...window.testController.presses.keys()],press:events.filter(e=>e.type==='press'&&e.key==='pointer:${fallbackPointer}').length,actions:events.filter(e=>e.type==='action').length,holds:events.filter(e=>e.type==='hold').length};})()`);
   assert.deepEqual(fallbackHeld,{presses:[`pointer:${fallbackPointer}`],press:1,actions:1,holds:1},'Uncaptured primary hold performs one press, one action and one 600 ms held action: '+JSON.stringify(await evaluate(`window.pointerTrace.slice(${fallbackStart})`)));
   const outside=await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();for(const [x,y] of [[5,5],[innerWidth-5,innerHeight-5],[5,innerHeight-5],[innerWidth-5,5]]){const e=document.elementFromPoint(x,y);if(e&&!e.closest('#loop-action-0'))return {x,y,target:e.id};}return null;})()`);
   assert(outside,'An outside pointer release target exists away from the main button');
   await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:outside.x,y:outside.y});
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:outside.x,y:outside.y,button:'left',clickCount:1});
   await delay(250);
   let afterFallbackHold;for(let n=0;n<120;++n){afterFallbackHold=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterFallbackHold.lastRequestId>=beforeFallbackHold.lastRequestId+2)break;await delay(50);}
   assert.equal(afterFallbackHold.lastRequestId,beforeFallbackHold.lastRequestId+2,'Outside release without pointer capture completes the held action with no duplicate release: '+JSON.stringify(await evaluate(`({events:window.pointerTrace.slice(${fallbackStart}),status:document.getElementById('native-status').textContent,disabled:document.getElementById('loop-action-0').disabled,caption:document.getElementById('loop-action-0').textContent})`)));
   const fallbackState=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const events=window.pointerTrace.slice(${fallbackStart});return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],release:events.filter(e=>e.type==='release'&&e.key==='pointer:${fallbackPointer}').length,cancel:events.filter(e=>e.type==='release'&&e.key==='pointer:${fallbackPointer}'&&e.cancel).length,pointerup:events.filter(e=>e.type==='pointerup').map(e=>e.target)};})()`);
   assert.equal(fallbackState.captured,null,'Outside primary release clears the captured pointer ID');
   assert.deepEqual(fallbackState.presses,[],'Outside primary release clears the held AionPerformance press');
   assert.equal(fallbackState.release,1,'Outside primary release calls the shared release path exactly once');
   assert.equal(fallbackState.cancel,0,'Outside pointerup is a normal release, not a cancellation');
   assert(fallbackState.pointerup.length===1&&fallbackState.pointerup[0]!=='loop-action-0','Pointerup was delivered outside the main button through the window fallback: '+JSON.stringify(fallbackState));
   await delay(200);assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,afterFallbackHold.lastRequestId,'Outside release never duplicates the held action or release');
   await evaluate(`delete document.getElementById('loop-action-0').setPointerCapture`);
   const blurStart=await evaluate(`window.pointerTrace.length`);
   const beforeBlurPress=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const blurPressAt=Date.now();
   await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});
   for(let n=0;n<40;++n){if(await evaluate(`Number.isInteger(document.getElementById('loop-action-0')._capturedPointer)&&window.testController.presses.size===1`))break;await delay(25);}
   const blurPointer=await evaluate(`document.getElementById('loop-action-0')._capturedPointer`);
   assert(Number.isInteger(blurPointer),'Blur test primary main-button press owns the captured pointer ID');
   let afterBlurPress;for(let n=0;n<80;++n){afterBlurPress=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterBlurPress.lastRequestId>beforeBlurPress.lastRequestId)break;await delay(25);}
   assert(afterBlurPress.lastRequestId>beforeBlurPress.lastRequestId,'Blur test held press sends its initial main action');
   await evaluate(`window.transportAudioReady=false`);
   await delay(220);
   assert(await evaluate(`!document.getElementById('loop-action-0').disabled`),'Transient audio-unavailable refresh keeps the blur-test captured button enabled before blur');
   const beforeBlur=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const blurEpoch=await evaluate(`window.testController.epoch`);
   await evaluate(`window.dispatchEvent(new Event('blur'))`);
   const blurredState=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],epoch:window.testController.epoch,disabled:main.disabled,releases:window.pointerTrace.slice(${blurStart}).filter(e=>e.type==='release').length};})()`);
   assert.equal(blurredState.captured,null,'Window blur clears stale main-button captured pointer state');
   assert.deepEqual(blurredState.presses,[],'Window blur cancels held AionPerformance pointer presses');
   assert(blurredState.epoch>blurEpoch,'Window blur invalidates held press timers');
   assert.equal(blurredState.releases,0,'Window blur cancellation does not synthesize a release');
   assert(blurredState.disabled,'Window blur removes captured protection so the inactive main button stays disabled');
   await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const init={isPrimary:true,pointerType:'mouse',bubbles:true,cancelable:true,button:0,buttons:0};main.dispatchEvent(new PointerEvent('pointerup',{...init,pointerId:${blurPointer}}));window.dispatchEvent(new PointerEvent('pointerup',{...init,pointerId:${blurPointer+7}}));})()`);
   await delay(180);
   const afterUnrelated=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const events=window.pointerTrace.slice(${blurStart});return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],disabled:main.disabled,releases:events.filter(e=>e.type==='release').length,pointerups:events.filter(e=>e.type==='pointerup').map(e=>e.id)};})()`);
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,beforeBlur.lastRequestId,'Later unrelated pointerup after blur does not release or duplicate a command');
   assert.equal(afterUnrelated.captured,null,'Later pointerup cannot restore stale captured-pointer state');
   assert.deepEqual(afterUnrelated.presses,[],'Later pointerup leaves the canceled press map empty');
   assert.equal(afterUnrelated.releases,0,'Later pointerup does not call AionPerformance.release after blur cancellation');
   assert(afterUnrelated.pointerups.includes(blurPointer)&&afterUnrelated.pointerups.includes(blurPointer+7),'Later unrelated pointerup reaches the main/window listeners');
   assert(afterUnrelated.disabled,'Later pointerup keeps the inactive structural main button disabled');
   await evaluate(`delete window.transportAudioReady`);
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1});
   const blurRemaining=Math.max(0,850-(Date.now()-blurPressAt));if(blurRemaining)await delay(blurRemaining);
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,beforeBlur.lastRequestId,'CDP release after blur does not release or duplicate the canceled held command');
   const blurFinal=await evaluate(`(()=>{const events=window.pointerTrace.slice(${blurStart});return {captured:document.getElementById('loop-action-0')._capturedPointer??null,presses:[...window.testController.presses.keys()],releases:events.filter(e=>e.type==='release').length};})()`);
   assert.equal(blurFinal.captured,null,'CDP release after blur leaves captured-pointer state cleared');
   assert.deepEqual(blurFinal.presses,[],'Canceled blur press does not revive at the 600 ms hold boundary');
   assert.equal(blurFinal.releases,0,'Canceled blur press never calls AionPerformance.release');
    const beforeKeyHold=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{code:'Digit1',key:'1',bubbles:true}));document.dispatchEvent(new KeyboardEvent('keydown',{code:'Digit1',key:'1',repeat:true,bubbles:true}));`);await delay(800);
   await evaluate(`document.dispatchEvent(new KeyboardEvent('keyup',{code:'Digit1',key:'1',bubbles:true}))`);
   let afterKeyHold;for(let n=0;n<120;++n){afterKeyHold=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterKeyHold.lastRequestId>=beforeKeyHold.lastRequestId+2)break;await delay(50);}assert.equal(afterKeyHold.lastRequestId,beforeKeyHold.lastRequestId+2,'Keyboard hold cuts now once and ignores auto-repeat');
   assert(await evaluate(`!window.pointerTrace.some(e=>e.type==='error')`),'Native press/release/hold produces no browser exceptions');
   // Inject only a generation notification, not an audio reset or fake PCM.
   const epochBefore=await evaluate(`window.testController.epoch`);
   await evaluate(`window.generationAction=window.testController.actions.action;window.testController.actions.action=()=>{};window.testController.press(0,'generation-check');window.generationHoldValid=window.testController.presses.get('generation-check').valid;window.testController.actions.action=window.generationAction;delete window.generationAction;window.generationEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks)message.result.generation++;payload=JSON.stringify(message);}return window.generationEmit.call(this,event,payload);}`);
   for(let n=0;n<60;++n){if(await evaluate(`window.testController.presses.size===0&&!window.generationHoldValid()`))break;await delay(50);}
   assert(await evaluate(`window.testController.epoch>${epochBefore}&&window.testController.presses.size===0&&!window.generationHoldValid()`),'Audio-generation notification cancels held timers and invalidates their queued token');
   await evaluate(`__JUCE__.backend.emitByBackend=window.generationEmit;delete window.generationEmit;delete window.generationHoldValid`);
   await delay(250);
   // A generation-change refresh also releases captured pointer state and cancels held presses.
   Object.assign(rect,await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`));
   assert(await evaluate(`document.elementFromPoint(${rect.x},${rect.y})?.id==='loop-action-0'&&!document.getElementById('loop-action-0').disabled`),'Generation-change test main button is enabled and visible');
   const pointerGenerationStart=await evaluate(`window.pointerTrace.length`);
   const pointerGenerationEpoch=await evaluate(`window.testController.epoch`);
   const beforePointerGeneration=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const pointerGenerationAt=Date.now();
   await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});
   for(let n=0;n<40;++n){if(await evaluate(`Number.isInteger(document.getElementById('loop-action-0')._capturedPointer)&&window.testController.presses.size===1`))break;await delay(25);}
   const pointerGenerationPointer=await evaluate(`document.getElementById('loop-action-0')._capturedPointer`);
   assert(Number.isInteger(pointerGenerationPointer),'Generation-change test primary main-button press owns the captured pointer ID');
   let afterPointerGenerationPress;for(let n=0;n<80;++n){afterPointerGenerationPress=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterPointerGenerationPress.lastRequestId>beforePointerGeneration.lastRequestId)break;await delay(25);}
   assert(afterPointerGenerationPress.lastRequestId>beforePointerGeneration.lastRequestId,'Generation-change test held press sends its initial main action');
   await evaluate(`window.transportAudioReady=false;window.pointerGenerationEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks)message.result.generation++;payload=JSON.stringify(message);}return window.pointerGenerationEmit.call(this,event,payload);}`);
   for(let n=0;n<80;++n){if(await evaluate(`window.testController.presses.size===0&&document.getElementById('loop-action-0')._capturedPointer===undefined&&document.getElementById('loop-action-0').disabled`))break;await delay(25);}
   await evaluate(`__JUCE__.backend.emitByBackend=window.pointerGenerationEmit;delete window.pointerGenerationEmit`);
   const generationCanceled=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],epoch:window.testController.epoch,disabled:main.disabled,releases:window.pointerTrace.slice(${pointerGenerationStart}).filter(e=>e.type==='release').length};})()`);
   assert.equal(generationCanceled.captured,null,'Generation-change refresh clears the captured pointer ID during a held press');
   assert.deepEqual(generationCanceled.presses,[],'Generation-change refresh cancels the held AionPerformance pointer press');
   assert(generationCanceled.epoch>pointerGenerationEpoch,'Generation-change refresh invalidates held press timers');
   assert.equal(generationCanceled.releases,0,'Generation-change refresh cancellation does not synthesize a release');
   assert(generationCanceled.disabled,'Structurally inactive main button stays disabled after generation-change pointer cleanup');
   const beforePointerGenerationUnrelated=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const init={isPrimary:true,pointerType:'mouse',bubbles:true,cancelable:true,button:0,buttons:0};main.dispatchEvent(new PointerEvent('pointerup',{...init,pointerId:${pointerGenerationPointer}}));window.dispatchEvent(new PointerEvent('pointerup',{...init,pointerId:${pointerGenerationPointer+7}}));})()`);
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1});
   await delay(180);
   const afterPointerGenerationUnrelated=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const events=window.pointerTrace.slice(${pointerGenerationStart});return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],disabled:main.disabled,releases:events.filter(e=>e.type==='release').length,pointerups:events.filter(e=>e.type==='pointerup').map(e=>e.id)};})()`);
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,beforePointerGenerationUnrelated.lastRequestId,'Later unrelated pointerup after generation cancellation sends no release or duplicate command');
   assert.equal(afterPointerGenerationUnrelated.captured,null,'Later pointerup cannot restore stale captured-pointer state after generation refresh');
   assert.deepEqual(afterPointerGenerationUnrelated.presses,[],'Later pointerup leaves the canceled press map empty after generation refresh');
   assert.equal(afterPointerGenerationUnrelated.releases,0,'Later pointerup does not call AionPerformance.release after generation cancellation');
   assert(afterPointerGenerationUnrelated.pointerups.includes(pointerGenerationPointer)&&afterPointerGenerationUnrelated.pointerups.includes(pointerGenerationPointer+7),'Later unrelated pointerup reaches the main/window listeners after generation refresh');
   assert(afterPointerGenerationUnrelated.disabled,'Later pointerup keeps the structurally disabled main button disabled after generation refresh');
   const remainingGenerationHold=Math.max(0,850-(Date.now()-pointerGenerationAt));if(remainingGenerationHold)await delay(remainingGenerationHold);
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,beforePointerGenerationUnrelated.lastRequestId,'Canceled generation-refresh press does not revive at the 600 ms hold boundary');
   assert(await evaluate(`window.testController.presses.size===0&&document.getElementById('loop-action-0')._capturedPointer===undefined&&document.getElementById('loop-action-0').disabled`),'Canceled generation-refresh press retains cleared pointer, empty press map and disabled main button');
   await evaluate(`delete window.transportAudioReady`);
   for(let n=0;n<40;++n){if(await evaluate(`!document.getElementById('loop-action-0').disabled`))break;await delay(50);}
   // Per-track DEL cancels a held main press without synthesizing a release and
   // clears that track's captured pointer so transient refreshes disable it.
   Object.assign(rect,await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`));
   const perTrackDeleteStart=await evaluate(`window.pointerTrace.length`);
   const perTrackDeleteTrackEpoch=await evaluate(`window.testController.trackEpoch.get(0)||0`);
   const beforePerTrackDelete=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const perTrackDeleteAt=Date.now();
   await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
   await call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1});
   for(let n=0;n<40;++n){if(await evaluate(`Number.isInteger(document.getElementById('loop-action-0')._capturedPointer)&&window.testController.presses.size===1`))break;await delay(25);}
   const deletePointer=await evaluate(`document.getElementById('loop-action-0')._capturedPointer`);
   assert(Number.isInteger(deletePointer),'Per-track DEL test primary main-button press owns the captured pointer ID');
   await evaluate(`window.perTrackDeleteValid=window.testController.presses.get('pointer:'+${deletePointer}).valid`);
   let afterDeletePress;for(let n=0;n<80;++n){afterDeletePress=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterDeletePress.lastRequestId>beforePerTrackDelete.lastRequestId)break;await delay(25);}
   assert(afterDeletePress.lastRequestId>beforePerTrackDelete.lastRequestId,'Per-track DEL test held press sends its initial main action');
   const beforePerTrackDeleteClick=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.querySelector('#loop-0 .loop-track-delete').click()`);
   const deletedPointerState=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const events=window.pointerTrace.slice(${perTrackDeleteStart});return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],trackEpoch:window.testController.trackEpoch.get(0)||0,disabled:main.disabled,releases:events.filter(e=>e.type==='release'&&e.key==='pointer:${deletePointer}').map(e=>e.cancel)};})()`);
   assert.equal(deletedPointerState.captured,null,'Per-track DEL clears the held main-button captured pointer ID');
   assert.deepEqual(deletedPointerState.presses,[],'Per-track DEL cancels the held AionPerformance pointer press');
   assert.equal(deletedPointerState.trackEpoch,perTrackDeleteTrackEpoch+1,'Per-track DEL advances the track epoch and invalidates held press timers');
   assert(!(await evaluate(`window.perTrackDeleteValid()`)),'Per-track DEL invalidates the held press validity token');
   assert.deepEqual(deletedPointerState.releases,[true],'Per-track DEL cancellation releases the held press once without a synthesized pointer release');
   await delay(150);
   let afterPerTrackDelete;for(let n=0;n<80;++n){afterPerTrackDelete=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterPerTrackDelete.lastRequestId>beforePerTrackDeleteClick.lastRequestId)break;await delay(25);}
   assert.equal(afterPerTrackDelete.lastRequestId,beforePerTrackDeleteClick.lastRequestId+1,'Per-track DEL sends its clear command once');
   await evaluate(`window.transportAudioReady=false`);
   await delay(250);
   assert(await evaluate(`document.getElementById('loop-action-0').disabled`),'Per-track DEL cleared capture so transient audio-unavailable refresh disables the main button');
   await evaluate(`delete window.transportAudioReady`);
   const beforePerTrackDeleteUp=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1});
   await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const init={isPrimary:true,pointerType:'mouse',bubbles:true,cancelable:true,button:0,buttons:0};main.dispatchEvent(new PointerEvent('pointerup',{...init,pointerId:${deletePointer}}));window.dispatchEvent(new PointerEvent('pointerup',{...init,pointerId:${deletePointer+7}}));})()`);
   await delay(180);
   const afterPerTrackDeleteUp=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const perTrackDeleteFinal=await evaluate(`(()=>{const main=document.getElementById('loop-action-0');const events=window.pointerTrace.slice(${perTrackDeleteStart});return {captured:main._capturedPointer??null,presses:[...window.testController.presses.keys()],releases:events.filter(e=>e.type==='release'&&e.key==='pointer:${deletePointer}').map(e=>e.cancel)};})()`);
   assert.equal(afterPerTrackDeleteUp.lastRequestId,beforePerTrackDeleteUp.lastRequestId,'Later pointerup after per-track DEL sends no duplicate command');
   assert.equal(perTrackDeleteFinal.captured,null,'Later pointerup cannot restore stale captured-pointer state after per-track DEL');
   assert.deepEqual(perTrackDeleteFinal.presses,[],'Later pointerup leaves the per-track DEL canceled press map empty');
   assert.deepEqual(perTrackDeleteFinal.releases,[true],'Later pointerup does not call AionPerformance.release after per-track DEL');
   const remainingPerTrackDeleteHold=Math.max(0,850-(Date.now()-perTrackDeleteAt));if(remainingPerTrackDeleteHold)await delay(remainingPerTrackDeleteHold);
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,beforePerTrackDeleteUp.lastRequestId,'Canceled per-track DEL press does not revive at the 600 ms hold boundary');
   await evaluate(`delete window.perTrackDeleteValid`);

   await evaluate(`for(const type of ['pointerdown','pointerup','pointercancel','lostpointercapture'])window.removeEventListener(type,window.tracePointer,true);AionPerformance.prototype.press=window.oldPress;AionPerformance.prototype.release=window.oldRelease;if(window.testController){window.testController.actions.action=window.oldAction;window.testController.actions.hold=window.oldHold;}window.removeEventListener('error',window.traceError);delete window.oldPress;delete window.oldRelease;delete window.oldAction;delete window.oldHold;delete window.testController;delete window.traceError;delete window.tracePointer;delete window.pointerTrace`);
   await evaluate(`__JUCE__.backend.emitByBackend=window.savedBackendEmit;delete window.savedBackendEmit;delete window.transportFixture`);
 }
 if(snapshot.audioReady){
   await delay(150);
   const beforeEmptyHistory=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyZ',key:'z',ctrlKey:true,bubbles:true}));document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyZ',key:'Z',ctrlKey:true,shiftKey:true,bubbles:true}));`);
   await delay(350);
   const afterEmptyHistory=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.equal(afterEmptyHistory.lastRequestId,beforeEmptyHistory.lastRequestId,'Empty Ctrl+Z/Ctrl+Shift+Z are silent no-ops like the original JS');
   // History presentation/routing only: no PCM is inserted or microphone captured.
   await evaluate(`window.savedBackendEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks){Object.assign(message.result.tracks[0],{state:'playing',length:512,undoCount:1,redoCount:1});message.result.nextUndo=0;message.result.nextRedo=0;}payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
   for(let n=0;n<40;++n){if(await evaluate(`!document.getElementById('btnGlobalUndo').disabled&&document.getElementById('btnGlobalUndo').textContent==='UNDO L1'`))break;await delay(50);}
   assert(await evaluate(`!document.getElementById('btnGlobalUndo').disabled&&!document.getElementById('btnGlobalRedo').disabled&&document.getElementById('btnGlobalRedo').textContent==='REDO L1'`),'Original global history labels and availability');
   const gestures=[`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='UNDO').click()`,`[...document.querySelectorAll('#loop-0 button')].find(b=>b.textContent==='REDO').click()`,`document.getElementById('btnGlobalUndo').click()`,`document.getElementById('btnGlobalRedo').click()`,`document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyZ',key:'z',ctrlKey:true,bubbles:true}))`,`document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyZ',key:'Z',metaKey:true,shiftKey:true,bubbles:true}))`];
   for(const gesture of gestures){const before=await evaluate(`AionNative.request({operation:'snapshot'})`);await evaluate(gesture);let ack;for(let n=0;n<60;++n){ack=await evaluate(`AionNative.request({operation:'snapshot'})`);if(ack.lastRequestId>before.lastRequestId)break;await delay(50);}assert(ack.lastRequestId>before.lastRequestId&&ack.rejected,'History gesture reaches real owner, which rejects snapshot-only history');}
   await evaluate(`__JUCE__.backend.emitByBackend=window.savedBackendEmit;delete window.savedBackendEmit`);
   for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('btnGlobalUndo').disabled&&document.getElementById('btnGlobalRedo').disabled`))break;await delay(50);}
   assert(await evaluate(`document.getElementById('btnGlobalUndo').disabled&&document.getElementById('btnGlobalRedo').disabled`),'History fixture restores empty native state');
   const beforeRepeat=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`window.historyFixtureBase=${beforeRepeat.lastRequestId};window.savedBackendEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks){const done=message.result.lastRequestId>window.historyFixtureBase;Object.assign(message.result.tracks[0],{state:'playing',length:512,undoCount:done?0:1,redoCount:done?1:0});message.result.nextUndo=done?-1:0;message.result.nextRedo=done?0:-1;if(done)message.result.rejected=false;}payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
   for(let n=0;n<40;++n){if(await evaluate(`!document.getElementById('btnGlobalUndo').disabled`))break;await delay(50);}
   await evaluate(`document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyZ',key:'z',ctrlKey:true,bubbles:true}));document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyZ',key:'z',ctrlKey:true,bubbles:true}));`);
   for(let n=0;n<40;++n){if((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId>beforeRepeat.lastRequestId)break;await delay(50);}
   await delay(300);
   assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,beforeRepeat.lastRequestId+1,'Repeated Undo stops at the newly acknowledged empty depth');
   await evaluate(`__JUCE__.backend.emitByBackend=window.savedBackendEmit;delete window.savedBackendEmit;delete window.historyFixtureBase`);

 }
 const invalid=await evaluate(`AionNative.request({operation:'setParameter',id:'masterGain',value:3})`);assert(!invalid.ok);
 const muted=await evaluate(`AionNative.request({operation:'setParameter',id:'masterGain',value:0})`);assert(muted.ok);
 if(!snapshot.inputAvailable){const missing=await evaluate(`AionNative.request({operation:'loop',action:'record',track:0,generation:${snapshot.generation||1},expiresAt:Date.now()+3000})`);assert(!missing.ok&&missing.error.includes('No native input'),'Missing input fails clearly without silently recording zeros');}
 const expired=await evaluate(`AionNative.request({operation:'loop',action:'record',track:0,generation:${snapshot.generation||1},expiresAt:Date.now()-1000})`);assert(!expired.ok&&expired.error.includes('expired'));
 if(snapshot.audioReady){
   const queued=await evaluate(`AionNative.request({operation:'loop',action:'play',track:0,generation:${snapshot.generation},expiresAt:Date.now()+3000})`);assert(queued.ok&&queued.queued);
   let ack;
   for(let n=0;n<40;++n){ack=await evaluate(`AionNative.request({operation:'snapshot'})`);if(ack.lastRequestId===queued.requestId)break;await delay(50);}
   assert.equal(ack.lastRequestId,queued.requestId);assert(ack.rejected,'Empty-track play must be rejected by the audio owner');
 }
 if(snapshot.audioReady) {
   const beforeStop=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.getElementById('native-stop-all').click()`);
   let stopped;
   for(let n=0;n<60;++n){stopped=await evaluate(`AionNative.request({operation:'snapshot'})`);if(stopped.lastRequestId>beforeStop.lastRequestId&&!stopped.rejected)break;await delay(50);}
   assert(stopped.lastRequestId>beforeStop.lastRequestId&&!stopped.rejected&&stopped.tracks.every(t=>t.state==='empty'),JSON.stringify(stopped));
 }
 const panicControl=await evaluate(`(()=>{const b=document.getElementById('native-panic');return b?{text:b.textContent.trim(),cls:b.classList.contains('project-panic'),inMod:!!b.closest('#mod-menu'),onclick:b.getAttribute('onclick'),disabled:b.disabled}:null;})()`);
 assert(panicControl&&panicControl.text==='[!!!] PANIC / RESET [!!!]'&&panicControl.cls&&panicControl.inMod&&panicControl.onclick===null,'Original header panic button stays in place and is activated by the native adapter');
 if(snapshot.audioReady){
   assert.equal(panicControl.disabled,false,'Panic button is enabled with audio readiness');
   const beforePanic=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.getElementById('native-panic').click();document.getElementById('native-panic').click();`);
   await delay(250);
   const afterPanic=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.equal(afterPanic.generation,beforePanic.generation,'Panic is non-destructive to audio generation');
   assert(afterPanic.tracks.every(t=>!['playing','recording','overdubbing','substituting','multiplying','armed','queued'].includes(t.state)),'Panic stops loop transport');
   assert((afterPanic.drones||[]).every(d=>!d.playing),'Panic stops drones');
   assert((afterPanic.samplers||[]).every(s=>!s.playing),'Panic stops samplers');
   assert(!afterPanic.tracker?.playing,'Panic stops tracker');
   assert(!['starting','recording','stopping','choosing'].includes(afterPanic.masterRecordState||'idle'),'Panic does not leave master recording active');
   assert(await evaluate(`!document.getElementById('native-panic').disabled`),'Panic button remains usable after repeated clicks');
 }
 // Standalone metronome controls are tested at zero click volume (no physical sound).
 const metroBefore=await evaluate(`AionNative.request({operation:'snapshot'})`);
 assert.equal(typeof metroBefore.metronomeEnabled,'boolean');
 assert((await evaluate(`AionNative.request({operation:'setParameter',id:'syncBpm',value:120})`)).ok);
 assert((await evaluate(`AionNative.request({operation:'setParameter',id:'metronomeEnabled',value:0})`)).ok);
 await evaluate(`document.getElementById('metronomeVol').value='0';document.getElementById('metronomeVol').dispatchEvent(new Event('input',{bubbles:true}));document.activeElement?.blur();`);
 const metroWait=async predicate=>{let value;for(let n=0;n<100;++n){value=await evaluate(`AionNative.request({operation:'snapshot'})`);if(predicate(value))return value;await delay(25);}assert.fail('Metronome snapshot '+JSON.stringify(value));};
 // A direct test RPC can observe accepted native state before the editor's
 // independent snapshot arrives. Check the actual UI state separately; keep
 // the original 100ms post-observation colour assertion below unchanged.
 const metroUiWait=async on=>{for(let n=0;n<100;++n){if(await evaluate(`document.getElementById('metronomeBtn').getAttribute('aria-pressed')===${JSON.stringify(String(on))}`))return;await delay(25);}assert.fail('Metronome UI did not observe '+(on?'ON':'OFF'));};
 await metroWait(s=>s.metronomeVolume===0);
 for(const [id,value] of [['metronomeEnabled',0.5],['metronomeVolume',-0.1],['metronomeVolume',2.01],['metronomeVolume','bad']])assert(!(await evaluate(`AionNative.request(${JSON.stringify({operation:'setParameter',id,value})})`)).ok,'Invalid metronome control rejected');
 assert(await evaluate(`!document.getElementById('metronomeBtn').disabled&&!document.getElementById('metronomeVol').disabled`));
 await evaluate(`document.getElementById('metronomeBtn').click()`);await metroWait(s=>s.metronomeEnabled);
 if(snapshot.audioReady)await metroWait(s=>s.metronomeFlash);
 await call('Input.dispatchKeyEvent',{type:'keyDown',code:'KeyN',key:'n',windowsVirtualKeyCode:78});
 await call('Input.dispatchKeyEvent',{type:'keyUp',code:'KeyN',key:'n',windowsVirtualKeyCode:78});await metroWait(s=>!s.metronomeEnabled);
 // All same-turn clicks must toggle the native value, not an old snapshot.
 await evaluate(`document.getElementById('metronomeBtn').click();document.getElementById('metronomeBtn').click();document.getElementById('metronomeBtn').click();`);await metroWait(s=>s.metronomeEnabled);await metroUiWait(true);
 await evaluate(`document.querySelector('#loop-0 .track-name').focus()`);
 await call('Input.dispatchKeyEvent',{type:'keyDown',code:'KeyN',key:'n',windowsVirtualKeyCode:78});
 await call('Input.dispatchKeyEvent',{type:'keyUp',code:'KeyN',key:'n',windowsVirtualKeyCode:78});await delay(100);
 assert((await evaluate(`AionNative.request({operation:'snapshot'})`)).metronomeEnabled,'Typing N never toggles the metronome');
 await evaluate(`document.activeElement.blur();document.dispatchEvent(new KeyboardEvent('keydown',{code:'KeyN',key:'n',repeat:true,bubbles:true}))`);await delay(100);
 assert((await evaluate(`AionNative.request({operation:'snapshot'})`)).metronomeEnabled,'Held N does not repeat');
 await evaluate(`document.getElementById('metronomeBtn').click()`);await metroWait(s=>!s.metronomeEnabled&&!s.metronomeFlash);await metroUiWait(false);
 await delay(100);assert.equal(await evaluate(`document.getElementById('metronomeBtn').style.backgroundColor`),'transparent','Disabled flash clears');
 assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).lastRequestId,metroBefore.lastRequestId,'Metronome never sends loop transport actions');
 await evaluate(`document.getElementById('metronomeVol').value='0.5';document.getElementById('metronomeVol').dispatchEvent(new Event('input',{bubbles:true}));`);await metroWait(s=>s.metronomeVolume===0.5);
 assert((await evaluate(`AionNative.request({operation:'setParameter',id:'syncBpm',value:${metroBefore.syncBpm}})`)).ok);
 // Labels use the original input and stay in C++ across a browser/editor reload.
 const label='Voz 1 + baixo Á 😀 <tag> " &';
 await evaluate(`(()=>{const e=document.querySelector('#loop-0 .track-name');if(e.disabled)throw Error('Name field is disabled');e.focus();})()`);
 const beforeName=await evaluate(`AionNative.request({operation:'snapshot'})`);
 await call('Input.insertText',{text:label});await delay(200);
 await call('Input.dispatchKeyEvent',{type:'keyDown',key:'1',code:'Digit1',windowsVirtualKeyCode:49});
 await call('Input.dispatchKeyEvent',{type:'keyUp',key:'1',code:'Digit1',windowsVirtualKeyCode:49});
 let named=await evaluate(`AionNative.request({operation:'snapshot'})`);
 assert.equal(named.tracks[0].name,label,'Original name input reaches C++');
 assert.equal(named.lastRequestId,beforeName.lastRequestId,'Typing names never sends audio transport commands');
 await call('Input.dispatchKeyEvent',{type:'keyDown',key:'Enter',code:'Enter',windowsVirtualKeyCode:13});
 await call('Input.dispatchKeyEvent',{type:'keyUp',key:'Enter',code:'Enter',windowsVirtualKeyCode:13});
 assert(await evaluate(`document.activeElement!==document.querySelector('#loop-0 .track-name')`),'Enter blurs the original input');
 for(const request of [{track:-1,name:'bad'},{track:20,name:'bad'},{track:0.5,name:'bad'},{track:0,name:7},{track:0,name:'a'.repeat(4097)},{track:0,name:'😀'.repeat(1025)}]) {
  const bad=await evaluate(`AionNative.request(${JSON.stringify({operation:'renameLoop',...request})})`);assert(!bad.ok,'Invalid label accepted');
 }
 assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks[0].name,label,'Invalid requests preserve the prior name');
 for(const boundary of ['a'.repeat(4096),'😀'.repeat(1024)]) {
  assert((await evaluate(`AionNative.request(${JSON.stringify({operation:'renameLoop',track:0,name:boundary})})`)).ok,'Exact UTF-8 limit is accepted');
  assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).tracks[0].name,boundary);
 }
 assert((await evaluate(`AionNative.request(${JSON.stringify({operation:'renameLoop',track:0,name:label})})`)).ok);
 for(let id=1;id<20;++id)assert((await evaluate(`AionNative.request({operation:'renameLoop',track:${id},name:'Loop label ${id}'})`)).ok);
 // Freeze dispatch only: DEL followed immediately by typing must keep the new name.
 const beforeNameClear=await evaluate(`AionNative.request({operation:'snapshot'})`);
 await evaluate(`window.namePump=AionCommandQueue.prototype.pump;AionCommandQueue.prototype.pump=function(){window.nameQueue=this;return window.namePump.call(this);};`);
 for(let n=0;n<40;++n){if(await evaluate(`!!window.nameQueue`))break;await delay(25);}
 await evaluate(`AionCommandQueue.prototype.pump=window.namePump;delete window.namePump;window.nameReady=window.nameQueue.ready;window.nameQueue.ready=()=>false;document.querySelector('#loop-19 .loop-track-delete').click();const field=document.querySelector('#loop-19 .track-name');field.focus();field.value='After DEL Á';field.dispatchEvent(new Event('input',{bubbles:true}));`);
 await delay(100);
 await evaluate(`window.nameQueue.ready=window.nameReady;delete window.nameReady;window.nameQueue.pump();`);
 for(let n=0;n<60;++n){named=await evaluate(`AionNative.request({operation:'snapshot'})`);if(named.lastRequestId>beforeNameClear.lastRequestId&&named.tracks[19].name==='After DEL Á')break;await delay(50);}
 assert(named.lastRequestId>beforeNameClear.lastRequestId,'Delayed DEL acknowledged by the audio owner');
 assert.equal(named.tracks[19].name,'After DEL Á','Typing after pending DEL survives its audio acknowledgement');
 assert((await evaluate(`AionNative.request({operation:'renameLoop',track:19,name:'Loop label 19'})`)).ok);
 // A controlled unrelated wait must not stall name editing or be discarded.
 const beforeNameWait=await evaluate(`AionNative.request({operation:'snapshot'})`);
 await evaluate(`(()=>{window.nameQueue.enqueue(()=>AionCommandQueue.wait,{track:18});const field=document.querySelector('#loop-17 .track-name');field.focus();field.value='Name while saving Á';field.dispatchEvent(new Event('input',{bubbles:true}));})()`);
 for(let n=0;n<24;++n){named=await evaluate(`AionNative.request({operation:'snapshot'})`);if(named.tracks[17].name==='Name while saving Á')break;await delay(50);}
 assert.equal(named.tracks[17].name,'Name while saving Á','Names bypass another track finalization wait');
 assert.equal(named.lastRequestId,beforeNameWait.lastRequestId,'Metadata never dispatches a transport action');
 assert(await evaluate(`window.nameQueue.items.some(item=>item.track===18)`),'Naming preserves another track deferred action');
 await evaluate(`window.nameQueue.reset();`);
 // Panic still goes first, but must not erase typed text waiting for dispatch.
 const beforeNamePanic=await evaluate(`AionNative.request({operation:'snapshot'})`);
 await evaluate(`(()=>{window.nameReady=window.nameQueue.ready;window.nameQueue.ready=()=>false;const field=document.querySelector('#loop-17 .track-name');field.value='Name survives STOP ALL Á';field.dispatchEvent(new Event('input',{bubbles:true}));document.getElementById('native-stop-all').click();window.nameQueue.ready=window.nameReady;delete window.nameReady;window.nameQueue.pump();})()`);
 for(let n=0;n<60;++n){named=await evaluate(`AionNative.request({operation:'snapshot'})`);if(named.lastRequestId>beforeNamePanic.lastRequestId&&named.tracks[17].name==='Name survives STOP ALL Á')break;await delay(50);}
 assert.equal(named.lastRequestId,beforeNamePanic.lastRequestId+1,'Only STOP ALL dispatches to the audio owner');
 assert.equal(named.tracks[17].name,'Name survives STOP ALL Á','STOP ALL preserves pending label edits');
 assert((await evaluate(`AionNative.request({operation:'renameLoop',track:17,name:'Loop label 17'})`)).ok);
 assert(await evaluate(`['native-input-fx-open','native-input-fx-chain','native-input-chain-preset','native-input-fx-preset','native-input-fx-links'].every(id=>!!document.querySelector('#inputTracksContainer #'+id))`),'shared input strip controls remain in the actual INPUT strip before reload');
 const reloadInputBefore=await evaluate(`AionNative.request({operation:'snapshot'})`);
 const reloadEqOriginalSlot=(reloadInputBefore.mixer?.inputs?.[0]?.fxSlots||[]).find(fx=>fx.slot===0)||null;
 assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:0,generation:s.generation,backend:'native:eq',enabled:true,preset:'Drums'});})()`)).ok,'input EQ preset fixture before reload');
 for(let n=0;n<80;++n){if(await evaluate(`(()=>{const summary=document.getElementById('native-input-fx-scope-active-count');if(document.querySelector('#native-input-0-fx-0-sel_eq')?.value!=='Drums'||document.querySelector('#native-input-0-fx-0-state')?.textContent!=='ACTIVE · Drums'||document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')!=='Input 0 FX placement 1 ACTIVE · Drums'||!summary?.title.includes('FX 1 Q: Drums')||summary.getAttribute('aria-label')!==summary.title)return false;const text=/^(\\d+)\\/(\\d+) ACTIVE$/.exec(summary.textContent||''),title=/^Input 0 FX chain: (\\d+) of (\\d+) placements active/.exec(summary.title||'');return !!text&&!!title&&text[1]===title[1]&&text[2]===title[2];})()`))break;await delay(50);}
 assert.equal(await evaluate(`document.querySelector('#native-input-0-fx-0-sel_eq')?.value`),'Drums','input EQ preset displayed before reload');
 assert.equal(await evaluate(`document.querySelector('#native-input-0-fx-0-state')?.textContent`),'ACTIVE · Drums','input EQ stored preset shown in placement status before reload');
 assert(await evaluate(`(()=>{const summary=document.getElementById('native-input-fx-scope-active-count');return !!summary&&summary.title.startsWith('Input 0 FX chain: ')&&summary.title.includes('FX 1 Q: Drums')&&summary.getAttribute('aria-label')===summary.title;})()`),'input EQ stored preset shown in summary tooltip before reload');
  assert.equal(await evaluate(`document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')`),'Input 0 FX placement 1 ACTIVE · Drums','input EQ placement aria-label shows stored preset before reload');
  assert(await evaluate(`(()=>{const summary=document.getElementById('native-input-fx-scope-active-count');return !!summary&&summary.getAttribute('aria-label')===summary.title&&summary.getAttribute('aria-label').includes('FX 1 Q: Drums')&&/^\\d+\\/\\d+ ACTIVE$/.test(summary.textContent||'');})()`),'input EQ summary aria-label mirrors its text and tooltip before reload');
 const savedSamplerChains=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const empty=await AionNative.request({operation:'sampler',action:'chainReset',id:2,generation:s.generation,expiresAt:Date.now()+4000});const custom=await AionNative.request({operation:'sampler',action:'chainSet',id:3,order:'QCB',effect:'equalizer',enabled:true,preset:2,generation:s.generation,expiresAt:Date.now()+4000});const after=await AionNative.request({operation:'snapshot'});return {empty:empty.ok,custom:custom.ok,after:after.samplers.slice(2,4).map(x=>({signalChain:x.signalChain,order:x.chain?.order,reverse:x.chain?.reverse,equalizer:!!x.chain?.equalizer?.enabled,preset:Number(x.chain?.equalizer?.preset)}))};})()`);
 assert(savedSamplerChains.empty&&savedSamplerChains.custom,'reload fixture saves explicit-empty and custom sampler chains');
 assert(savedSamplerChains.after[0]?.signalChain===''&&savedSamplerChains.after[0].order===''&&!savedSamplerChains.after[0].reverse&&!savedSamplerChains.after[0].equalizer,'explicit-empty sampler fixture starts from an empty bypass chain: '+JSON.stringify(savedSamplerChains));
 assert(savedSamplerChains.after[1]?.signalChain==='QCB'&&savedSamplerChains.after[1].order==='QCB'&&!savedSamplerChains.after[1].reverse&&savedSamplerChains.after[1].equalizer&&savedSamplerChains.after[1].preset===2,'custom sampler fixture keeps its order and enabled preset state: '+JSON.stringify(savedSamplerChains));
 await call('Page.reload');
 for(let n=0;n<80;++n){if(await evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`))break;await delay(100);}
 await delay(200);
 let reloadedFxState=null,reloadedSharedUi=null,reloadedSamplerDefault=null,reloadedSamplerChains=null;
 for(let n=0;n<120;++n){
  reloadedFxState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  reloadedSamplerDefault=await evaluate(`(()=>{const root=document.getElementById('sampler-track-0');if(!root)return null;const q=s=>root.querySelector(s);const links=q('[data-sampler-fx-links="0"]');const rows=[...(links?.children||[])];return {chain:q('[data-sampler-chain="0"]')?.value,letters:rows.map(h=>h.querySelector('input')?.dataset?.samplerFx),placed:rows.slice(1).every(h=>h.querySelector('button')?.dataset?.placed==='true'&&!h.querySelector('input')?.disabled),checked:rows.every(h=>!h.querySelector('input')?.checked)};})()`);
  reloadedSamplerChains=await evaluate(`(()=>{const dom=id=>{const root=document.getElementById('sampler-track-'+id);if(!root)return null;const q=s=>root.querySelector(s);const links=q('[data-sampler-fx-links="'+id+'"]');const rows=[...(links?.children||[])];return {chain:q('[data-sampler-chain="'+id+'"]')?.value,letters:rows.map(h=>h.querySelector('input')?.dataset?.samplerFx),checked:rows.map(h=>!!h.querySelector('input')?.checked),placed:rows.slice(1).every(h=>h.querySelector('button')?.dataset?.placed==='true'&&!h.querySelector('input')?.disabled)};};return {empty:dom(2),custom:dom(3)};})()`);
  reloadedSharedUi=await evaluate(`(()=>{const panel=document.getElementById('native-input-fx-panel'),strip=document.getElementById('inputTracksContainer');if(!panel||!strip)return {found:false};const wrappers=[...panel.querySelectorAll('.input-fx-placement')].map(w=>({slot:w.dataset.inputSlot,backend:w.dataset.backend,effect:w.dataset.effect,module:w.querySelector('.retro-module')?.dataset.fxScope,moduleSlot:w.querySelector('.retro-module')?.dataset.inputSlot}));const ids=[...panel.querySelectorAll('[id]')].map(e=>e.id);return {found:true,strip:['native-input-fx-open','native-input-fx-chain','native-input-chain-preset','native-input-fx-preset','native-input-fx-links'].every(id=>!!strip.querySelector('#'+id)),panelPresent:!!document.querySelector('#fx-controls-container > #native-input-fx-panel'),panelVisible:panel.getBoundingClientRect().height>0,wrappers,uniqueIds:new Set(ids).size===ids.length,chain:document.getElementById('native-input-fx-chain').value,links:[...document.querySelectorAll('#native-input-fx-links button[data-placed="true"]')].map(e=>e.dataset.letter).join('')};})()`);
  const slots=(reloadedFxState.mixer?.inputs?.[0]?.fxSlots||[]).slice().sort((x,y)=>x.slot-y.slot);
  const emptySampler=reloadedFxState.samplers?.[2],customSampler=reloadedFxState.samplers?.[3];
  if(reloadedSharedUi.found&&reloadedSharedUi.wrappers.length===slots.length&&slots.every((fx,index)=>reloadedSharedUi.wrappers[index].slot===String(fx.slot)&&reloadedSharedUi.wrappers[index].backend===fx.backend&&reloadedSharedUi.wrappers[index].module==='input'&&reloadedSharedUi.wrappers[index].moduleSlot===String(fx.slot))&&reloadedSamplerDefault?.chain===defaultSamplerChain&&reloadedSamplerDefault.letters.join('')==='reverse'+defaultSamplerChain&&reloadedSamplerDefault.placed&&reloadedSamplerDefault.checked&&
     reloadedSamplerChains?.empty?.chain===''&&reloadedSamplerChains.empty.letters.join('')==='reverse'&&reloadedSamplerChains.empty.placed&&emptySampler?.signalChain===''&&emptySampler.chain?.order===''&&!emptySampler.chain?.reverse&&!emptySampler.chain?.equalizer?.enabled&&
     reloadedSamplerChains?.custom?.chain==='QCB'&&reloadedSamplerChains.custom.letters.join('')==='reverseQCB'&&reloadedSamplerChains.custom.checked.join(',')==='false,true,false,false'&&reloadedSamplerChains.custom.placed&&customSampler?.signalChain==='QCB'&&customSampler.chain?.order==='QCB'&&!customSampler.chain?.reverse&&customSampler.chain?.equalizer?.enabled===true&&Number(customSampler.chain?.equalizer?.preset)===2)break;
  await delay(50);
 }
 assert(reloadedSamplerDefault?.chain===defaultSamplerChain&&reloadedSamplerDefault.letters.join('')==='reverse'+defaultSamplerChain&&reloadedSamplerDefault.placed&&reloadedSamplerDefault.checked,'Reload repaints the derived default sampler chain with all matching neutral links: '+JSON.stringify(reloadedSamplerDefault));
 assert(reloadedSamplerChains?.empty?.chain===''&&reloadedSamplerChains.empty.letters.join('')==='reverse'&&reloadedSamplerChains.empty.placed&&reloadedFxState?.samplers?.[2]?.signalChain===''&&reloadedFxState.samplers[2].chain?.order===''&&!reloadedFxState.samplers[2].chain?.reverse&&!reloadedFxState.samplers[2].chain?.equalizer?.enabled,'Reload preserves an explicit-empty sampler chain without regaining the default: '+JSON.stringify({sampler:reloadedFxState?.samplers?.[2],dom:reloadedSamplerChains?.empty}));
 assert(reloadedSamplerChains?.custom?.chain==='QCB'&&reloadedSamplerChains.custom.letters.join('')==='reverseQCB'&&reloadedSamplerChains.custom.checked.join(',')==='false,true,false,false'&&reloadedSamplerChains.custom.placed&&reloadedFxState?.samplers?.[3]?.signalChain==='QCB'&&reloadedFxState.samplers[3].chain?.order==='QCB'&&!reloadedFxState.samplers[3].chain?.reverse&&reloadedFxState.samplers[3].chain?.equalizer?.enabled===true&&Number(reloadedFxState.samplers[3].chain?.equalizer?.preset)===2,'Reload preserves a saved custom sampler chain and enabled effect state: '+JSON.stringify({sampler:reloadedFxState?.samplers?.[3],dom:reloadedSamplerChains?.custom}));
 assert(reloadedSharedUi.found&&reloadedSharedUi.strip&&reloadedSharedUi.panelPresent,'reload keeps shared input strip/panel markup');
 assert(reloadedSharedUi.uniqueIds,'reload preserves unique shared panel DOM IDs');
 assert.equal([...reloadedSharedUi.links].sort().join(''),[...reloadedSharedUi.chain].sort().join(''),'reloaded placed markers match the native chain letters: '+JSON.stringify({chain:reloadedSharedUi.chain,links:reloadedSharedUi.links}));
 assert.equal(await evaluate(`document.querySelectorAll('#native-input-fx-links input').length`),[...reloadedSharedUi.chain].length,'reload keeps one canonical input FX link per chain member');
 const reloadedScope=await evaluate(`(()=>{const tab=document.getElementById('native-fx-tab-input-0'),panel=document.getElementById('native-input-fx-panel'),eq=document.getElementById('native-eq-enabled')?.closest('.retro-module');const labels=()=>{const q=id=>document.getElementById(id)?.getAttribute('aria-label')??null;return {enabled:q('native-input-0-fx-0-native-eq-enabled'),preset:q('native-input-0-fx-0-sel_eq'),reset:q('native-input-0-fx-0-native-eq-reset'),gain:q('native-input-0-fx-0-eqP1Gain')};};const before={tab:!!tab,panelVisible:!!panel&&panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0,labels:labels()};if(tab)tab.click();const inputScope={panelVisible:!!panel&&panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0,panels:document.getElementById('native-input-fx-panels')?.children.length>0,strip:!!document.querySelector('#inputTracksContainer #native-input-fx-chain'),labels:labels()};document.querySelector('#fx-tabs-container button:nth-child(1)').click();const restored={panelVisible:!!panel&&panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0,labels:labels()};return {before,inputScope,restored,loopLabels:{enabled:document.getElementById('native-eq-enabled')?.getAttribute('aria-label')??null,preset:document.getElementById('sel_eq')?.getAttribute('aria-label')??null}};})()`);
 assert(reloadedScope.before.tab&&reloadedScope.before.eqVisible&&!reloadedScope.before.panelVisible,'reload starts in track scope with shared input panel hidden and track effects visible');
 assert(reloadedScope.inputScope.panelVisible&&!reloadedScope.inputScope.eqVisible&&reloadedScope.inputScope.panels&&reloadedScope.inputScope.strip,'reloaded input tab shows only the shared input panel and strip controls');
 assert(!reloadedScope.restored.panelVisible&&reloadedScope.restored.eqVisible,'loop tab after reload restores track scope visibility');
 const reloadedNestedLabels={enabled:'Input 0 FX placement 1 EQ enabled',preset:'Input 0 FX placement 1 EQ preset',reset:'Input 0 FX placement 1 EQ RESET',gain:'Input 0 FX placement 1 EQ P1 G'};
 assert.deepEqual(reloadedScope.before.labels,reloadedNestedLabels,'reloaded inactive input placement keeps nested control accessible names');
 assert.deepEqual(reloadedScope.inputScope.labels,reloadedNestedLabels,'active input scope keeps identical nested control accessible names');
 assert.deepEqual(reloadedScope.restored.labels,reloadedNestedLabels,'inactive input scope after tab switch keeps identical nested control accessible names');
 assert.deepEqual(reloadedScope.loopLabels,{enabled:null,preset:'EQ Preset'},'reloaded loop-track panel keeps its original aria-labels');
 await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
 await delay(100);
 const reloadedEqPreset=await evaluate(`(()=>{const s=document.getElementById('native-input-0-fx-0-sel_eq'),p=document.getElementById('native-input-fx-panel'),status=document.getElementById('native-input-0-fx-0-state'),placement=document.querySelector('.input-fx-placement[data-input-slot="0"]'),scope=document.getElementById('native-input-fx-scope-active-count');return {value:s?.value,panelVisible:!!p&&p.getBoundingClientRect().height>0,status:status?.textContent,statusLabel:status?.getAttribute('aria-label'),statusRole:status?.getAttribute('role'),statusLive:status?.getAttribute('aria-live'),placementName:placement?.getAttribute('aria-label'),title:scope?.title,label:scope?.getAttribute('aria-label')};})()`);
 assert.equal(reloadedEqPreset.value,'Drums','reloaded input EQ panel restores the stored preset name');
 assert.equal(reloadedEqPreset.status,'ACTIVE · Drums','reloaded input EQ placement header/status restores the stored preset name');
  assert.equal(reloadedEqPreset.statusLabel,'Input 0 FX placement 1 ACTIVE · Drums','reloaded input EQ placement aria-label restores the stored preset name');
  assert.equal(reloadedEqPreset.statusRole,'status','reloaded placement status keeps its live status role');
  assert.equal(reloadedEqPreset.statusLive,'polite','reloaded placement status keeps polite live updates');
  assert.equal(reloadedEqPreset.placementName,'Input 0 FX placement 1 EQ (Q)','reloaded placement section keeps its accessible name');
 assert(reloadedEqPreset.title.startsWith('Input 0 FX chain: ')&&reloadedEqPreset.title.includes('FX 1 Q: Drums'),'reloaded input FX scope summary tooltip restores the stored preset name');
  assert(reloadedEqPreset.label===reloadedEqPreset.title&&reloadedEqPreset.label.includes('FX 1 Q: Drums'),'reloaded input FX scope summary aria-label restores the stored preset name');
 assert(reloadedEqPreset.panelVisible,'reloaded input EQ preset selector is visible in the shared panel');
 await evaluate(`document.querySelector('#fx-tabs-container button:nth-child(1)').click()`);
 const reloadEqRestore=reloadEqOriginalSlot?{backend:reloadEqOriginalSlot.backend,enabled:reloadEqOriginalSlot.enabled,...(reloadEqOriginalSlot.preset?{preset:reloadEqOriginalSlot.preset}:reloadEqOriginalSlot.parameters&&reloadEqOriginalSlot.backend!=='empty'?{parameters:reloadEqOriginalSlot.parameters}:{})}:{backend:'empty'};
 assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:0,generation:s.generation,...${JSON.stringify(reloadEqRestore)}});})()`)).ok,'input EQ reload fixture restored');
 for(let n=0;n<80;++n){
  const restoredEq=await evaluate(`AionNative.request({operation:'snapshot'})`);
  const fx=restoredEq.mixer?.inputs?.[0]?.fxSlots?.find(item=>item.slot===0);
  if((reloadEqOriginalSlot?fx?.backend===reloadEqOriginalSlot.backend&&(fx?.preset||'')===(reloadEqOriginalSlot.preset||''):!fx))break;
  await delay(50);
 }
 console.log('PASS: actual WebView2 Effects Controls INPUT 0 tab reuses shared regular panels, keeps input controls out of INPUT, preserves input/track state across tab switches and restores native shared panels after reload');
 if(droneChainSmoke){
  let persistedDronePreset=null;
  for(let n=0;n<120;++n){
   persistedDronePreset=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const card=document.querySelector('#drone-instances-container [data-drone="0"]');const select=card?.querySelector('[data-drone-chain-preset]');const option=select?[...select.options].find(o=>o.value===${JSON.stringify(droneChainSmoke.userValue)}):null;const prst=card?.querySelector('[data-drone-preset]');const prstOptions=prst?[...prst.options].map(o=>({value:o.value,text:o.textContent,disabled:o.disabled})):[];return {order:s.drones[0].signalChain,chainOrder:s.drones[0].chain?.order,chainField:card?.querySelector('[data-drone-chain]')?.value,hasB:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx-link="B"]'),bToggle:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx="B"]'),unavailableB:!!card?.querySelector('[data-drone-fx-links] [data-drone-fx-unavailable="B"]'),option:option?{value:option.value,text:option.textContent,disabled:option.disabled}:null,selectValue:select?.value,selectDisabled:select?.disabled,placeholder:select?.options?.[0]?.textContent,synthPreset:s.drones[0].synthPreset,envMod:s.drones[0].params.envMod,fmAmt:s.drones[0].params.fmAmt,lfoRate:s.drones[0].params.lfoRate,drive:s.drones[0].params.drive,pan:s.drones[0].params.pan,prstValue:prst?.value,prstDisabled:prst?.disabled,prstPlaceholder:prstOptions[0],prstOptions};})()`);
   if(persistedDronePreset.order==='BQ'&&persistedDronePreset.option&&persistedDronePreset.chainField==='BQ'&&persistedDronePreset.hasB&&persistedDronePreset.bToggle&&!persistedDronePreset.unavailableB&&persistedDronePreset.selectValue===''&&persistedDronePreset.placeholder==='-- CHAIN --'&&persistedDronePreset.synthPreset==='Broken Circuit'&&persistedDronePreset.prstValue==='Broken Circuit'&&persistedDronePreset.prstOptions.length===25)break;
   await delay(50);
  }
  assert.equal(persistedDronePreset.order,'BQ','reload keeps recalled user chain order in native drone state');
  assert.equal(persistedDronePreset.chainOrder,'BQ','reload keeps exact native chain positions');
  assert(persistedDronePreset.option&&!persistedDronePreset.option.disabled&&persistedDronePreset.option.text==='[CHAIN] '+droneChainSmoke.name,'reload keeps saved user chain preset option by stable ID');
  assert.equal(persistedDronePreset.chainField,'BQ','reload repaints recalled drone chain field');
  assert(persistedDronePreset.hasB&&persistedDronePreset.bToggle&&!persistedDronePreset.unavailableB,'reload keeps supported B Reverb link/toggle available and removes the unavailable placeholder');
  assert.equal(persistedDronePreset.placeholder,'-- CHAIN --');
  assert.equal(persistedDronePreset.selectValue,'');
  assert.equal(persistedDronePreset.selectDisabled,false,'reloaded drone chain preset selector stays enabled');
  assert.equal(persistedDronePreset.synthPreset,'Broken Circuit','reload keeps remembered factory synth preset name in native state');
  assert(Math.abs(Number(persistedDronePreset.envMod)+1000)<1e-6&&Math.abs(Number(persistedDronePreset.lfoRate)-45)<1e-6&&Math.abs(Number(persistedDronePreset.fmAmt)-1000)<1e-6&&Math.abs(Number(persistedDronePreset.drive)-42)<1e-6&&Math.abs(Number(persistedDronePreset.pan)-0.4)<1e-6,'reload keeps recalled synth parameters and untouched controls');
  assert.equal(persistedDronePreset.prstValue,'Broken Circuit','reloaded PRST selector shows the remembered factory preset');
  assert.equal(persistedDronePreset.prstDisabled,false,'reloaded PRST selector stays enabled');
  assert.equal(persistedDronePreset.prstPlaceholder.value,'');assert.equal(persistedDronePreset.prstPlaceholder.text,'-- PRESET --');assert(!persistedDronePreset.prstPlaceholder.disabled,'reloaded PRST keeps its placeholder');
  assert.equal(persistedDronePreset.prstOptions.length,25,'reloaded PRST lists placeholder, every analog factory preset and populated User/Other');
  assert(persistedDronePreset.prstOptions.some(o=>o.value==='Broken Circuit'&&!o.disabled),'reloaded PRST exposes the recalled factory preset');
  assert(persistedDronePreset.prstOptions.some(o=>o.value===droneChainSmoke.userPresetName&&!o.disabled),'reloaded PRST exposes the saved user preset under User/Other');
  const persistedUserSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const list=await AionNative.request({operation:'drone',action:'userPresetList'});return {snapshot:s.droneUserPresets||[],presets:list.presets||[],revision:s.droneUserPresetRevision};})()`);
  assert(persistedUserSynth.snapshot.some(p=>Number(p.id)===droneChainSmoke.userPresetId&&p.name===droneChainSmoke.userPresetName),'reload keeps saved user synth preset ID/name in the snapshot');
  assert(persistedUserSynth.presets.some(p=>Number(p.id)===droneChainSmoke.userPresetId&&p.name===droneChainSmoke.userPresetName&&p.params&&Object.keys(p.params).length===38&&Number(p.model)===0),'reload keeps saved model-aware user synth preset params in the native library');
  const cleaned=await evaluate(`(async()=>{const t=${JSON.stringify({presetId:droneChainSmoke.presetId,unsupportedPresetId:droneChainSmoke.unsupportedPresetId,originalLoopChain:droneChainSmoke.originalLoopChain,originalDrone0Chain:droneChainSmoke.originalDrone0Chain})};const s=await AionNative.request({operation:'snapshot'});const a=await AionNative.request({operation:'mixer',action:'deleteChainPreset',presetId:t.presetId,generation:s.generation});const u=await AionNative.request({operation:'mixer',action:'deleteChainPreset',presetId:t.unsupportedPresetId,generation:s.generation});const b=t.originalDrone0Chain?await AionNative.request({operation:'drone',action:'chainSet',id:0,order:t.originalDrone0Chain}):await AionNative.request({operation:'drone',action:'chainReset',id:0});const c=await AionNative.request({operation:'signalChain',action:'set',track:19,order:t.originalLoopChain,generation:s.generation,expiresAt:Date.now()+3000});return {a:a.ok,u:u.ok,b:b.ok,c:c.ok};})()`);
  assert(cleaned.a&&cleaned.u&&cleaned.b&&cleaned.c,'smoke drone preset fixture cleaned up');
  await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');s.value='';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);
  let clearedSynth=null;
  for(let n=0;n<80;++n){
   clearedSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const sel=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-preset]');return {preset:s.drones[0].synthPreset,value:sel?.value};})()`);
   if(clearedSynth.preset===''&&clearedSynth.value==='')break;
   await delay(50);
  }
  assert.equal(clearedSynth.preset,'','placeholder clears the remembered factory synth preset name');
  assert.equal(clearedSynth.value,'','cleared PRST selector returns to placeholder');
  const cleanedUserSynth=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'drone',action:'userPresetDelete',presetId:${droneChainSmoke.userPresetId},expectedLibraryRevision:s.droneUserPresetRevision,generation:s.generation,expiresAt:Date.now()+3000});})()`);
  assert(cleanedUserSynth.ok,'reloaded user synth preset fixture cleaned up');
  for(let n=0;n<80;++n){const restored=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const options=[...document.querySelectorAll('#drone-instances-container [data-drone="0"] [data-drone-chain-preset] option')];return {drone:s.drones[0].signalChain,loop:s.tracks[19].signalChain,options:options.some(o=>o.value===${JSON.stringify(droneChainSmoke.userValue)}||o.value===${JSON.stringify(droneChainSmoke.unsupportedUserValue)})};})()`);if(restored.drone===(droneChainSmoke.originalDrone0Chain||'')&&restored.loop===droneChainSmoke.originalLoopChain&&!restored.options)break;await delay(50);}
  console.log('PASS: actual WebView2 drone card FX CHAIN and PRST selectors keep shared catalogs, ordered revision-fenced recall, placeholder reset/clear, rejection rollback and reload persistence');
 }
 assert.equal(await evaluate(`document.querySelector('#loop-0 .track-name').value`),label,'Reload retains names from native session and escapes markup');
 assert.equal(await evaluate(`document.querySelectorAll('#loopContainer tag').length`),0,'Name is text, never injected markup');
 named=await evaluate(`AionNative.request({operation:'snapshot'})`);
 for(let id=1;id<20;++id)assert.equal(named.tracks[id].name,'Loop label '+id,'Independent native labels');
 // Reload constructed a new scheduler; test the actual DEL ALL button as well.
 await evaluate(`window.namePump=AionCommandQueue.prototype.pump;AionCommandQueue.prototype.pump=function(){window.nameQueue=this;return window.namePump.call(this);};`);
 for(let n=0;n<40;++n){if(await evaluate(`!!window.nameQueue`))break;await delay(25);}
 const beforeGlobalNameClear=await evaluate(`AionNative.request({operation:'snapshot'})`);
 await evaluate(`(()=>{AionCommandQueue.prototype.pump=window.namePump;delete window.namePump;window.nameReady=window.nameQueue.ready;window.nameQueue.ready=()=>false;const confirm=window.confirm;window.confirm=()=>true;try{document.querySelector('#mod-menu [data-i18n="CLEAR_ALL"]').click();}finally{window.confirm=confirm;}const field=document.querySelector('#loop-0 .track-name');field.focus();field.value='Name after DEL ALL Á';field.dispatchEvent(new Event('input',{bubbles:true}));window.nameQueue.ready=window.nameReady;delete window.nameReady;window.nameQueue.pump();})()`);
 for(let n=0;n<60;++n){named=await evaluate(`AionNative.request({operation:'snapshot'})`);if(named.lastRequestId>beforeGlobalNameClear.lastRequestId&&named.tracks[0].name==='Name after DEL ALL Á')break;await delay(50);}
 assert.equal(named.lastRequestId,beforeGlobalNameClear.lastRequestId+1,'DEL ALL acknowledged once');
 assert.equal(named.tracks[0].name,'Name after DEL ALL Á','Name typed after DEL ALL waits for its acknowledgement');
 assert(named.tracks.slice(1).every(t=>t.name===''),'DEL ALL clears other names');
 for(let id=0;id<20;++id)assert((await evaluate(`AionNative.request({operation:'renameLoop',track:${id},name:''})`)).ok);
 await delay(200);
 const dom=await evaluate(`({handlers:[...document.querySelectorAll('#loopContainer *')].flatMap(e=>[...e.attributes].filter(a=>/^on/i.test(a.name))).length,unsupported:[...document.querySelectorAll('#loopContainer button')].filter(e=>e.textContent.trim()==='SAVE').every(e=>e.disabled),hasAudioContext:!!window.state?.audioContext,master:document.getElementById('native-master').value})`);
 assert.equal(dom.handlers,0);assert(dom.unsupported&&!dom.hasAudioContext);assert.equal(Number(dom.master),0);
 await evaluate(`document.documentElement.style.scrollBehavior='auto';window.scrollTo({top:0,behavior:'instant'})`);
 const screenshot=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});fs.writeFileSync(path.join(output,'native-looper-top.png'),Buffer.from(screenshot.data,'base64'));
 await evaluate(`document.getElementById('loopContainer').scrollIntoView({behavior:'instant',block:'start'})`);await delay(150);
 const hit=await evaluate(`(()=>{const b=document.getElementById('loop-action-0'),r=b.getBoundingClientRect();return {visible:r.top>=0&&r.bottom<=innerHeight,hit:document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)===b,disabled:b.disabled,rect:{x:r.x,y:r.y,w:r.width,h:r.height},under:document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)?.outerHTML.slice(0,500)};})()`);
 assert(hit.visible&&hit.hit,JSON.stringify(hit));if(snapshot.audioReady)assert(!hit.disabled,'Record control is disabled');
 const loops=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});fs.writeFileSync(path.join(output,'native-looper-cards.png'),Buffer.from(loops.data,'base64'));
 console.log('PASS: native WebView2, 20 original loop cards, IPC snapshots/parameter validation, expired-command rejection, '+(snapshot.audioReady?'audio-owner acknowledgements':'audio inactive')+', disabled unported controls, no legacy audio context');
 console.log(JSON.stringify({frame:snapshot.frame,sampleRate:snapshot.sampleRate,dom,info}));
 // The layout regression uses a separate CDP connection while this suite is
 // idle, restores native input state, and exercises actual per-input panels.
 console.log(require('node:child_process').execFileSync(process.execPath,[path.join(__dirname,'InputFxLayoutUi.cjs')],{encoding:'utf8',timeout:120000}));
 console.log(require('node:child_process').execFileSync(process.execPath,[path.join(__dirname,'PluginLibraryUi.cjs')],{encoding:'utf8',timeout:150000}));
 console.log(require('node:child_process').execFileSync(process.execPath,[path.join(__dirname,'StandaloneConfigRestart.cjs')],{encoding:'utf8',timeout:240000}));
 ws.close();
})().catch(e=>{console.error(e);debugSocket?.close();process.exitCode=1;});
