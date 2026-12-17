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
 let target;
 for(let n=0;n<80;++n){try{const list=await(await fetch('http://127.0.0.1:9234/json')).json();target=list.find(t=>t.type==='page'&&t.url.includes('juce.backend'));if(target)break;}catch{}await delay(250);}
 assert(target,'Native WebView2 page not found');
 const ws=debugSocket=new WebSocket(target.webSocketDebuggerUrl);await new Promise((r,j)=>{ws.addEventListener('open',r,{once:true});ws.addEventListener('error',j,{once:true});});
 let seq=0;const requests=new Map();
 ws.addEventListener('message',event=>{const reply=JSON.parse(event.data);if(reply.id&&requests.has(reply.id)){requests.get(reply.id)(reply);requests.delete(reply.id);}});
 const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++seq;const timer=setTimeout(()=>{requests.delete(id);reject(Error('CDP timeout '+method));},10000);requests.set(id,reply=>{clearTimeout(timer);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});ws.send(JSON.stringify({id,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 await call('Runtime.enable');
 await call('Emulation.setFocusEmulationEnabled',{enabled:true});
 let info;
 for(let n=0;n<60;++n){info=await evaluate(`({cards:document.querySelectorAll('#loopContainer > div').length,status:document.getElementById('native-status')?.textContent,native:typeof window.AionNative?.request})`);if(info.cards===20)break;await delay(150);}
 assert.equal(info.cards,20,JSON.stringify(info));assert.equal(info.native,'function');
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
 // Native INPUT strip controls, meters and the persistent unmonitored-input
 // capture warning; snapshots are only presented, no OS dialog/recording starts.
 {
  const strip=await evaluate(`(()=>{const el=id=>document.getElementById(id),input=document.getElementById('inputTracksContainer'),panel=document.getElementById('native-input-fx-panel');return {present:['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo','native-monitor-level','native-monitor','native-input-meter','native-rec-meter','native-input-capture-indicator','native-input-capture-warning'].every(id=>!!el(id)),enabled:['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo','native-monitor-level','native-monitor'].every(id=>!el(id).disabled),meter:el('native-input-meter').textContent,recMeter:el('native-rec-meter').textContent,fxInInput:['native-input-fx-slot','native-input-fx-preset','native-input-eq-enabled','native-input-eq-p1Gain','native-input-eq-reset-flat','native-input-eq-clear-slot','native-input-compressor-enabled','native-input-compressor-preset','native-input-compressor-threshold','native-input-compressor-gain','native-input-delay-enabled','native-input-delay-preset','native-input-delay-time','native-input-delay-mix','native-input-delay-sync','native-input-drive-enabled','native-input-drive-preset','native-input-drive-amount','native-input-drive-mix','native-input-reverb-enabled','native-input-reverb-preset','native-input-reverb-volume','native-input-reverb-mix','native-input-dusk-enabled','native-input-dusk-preset','native-input-dusk-time','native-input-dusk-grainMix'].filter(id=>!!input.querySelector('#'+id)).length,panelPresent:!!document.querySelector('#fx-controls-container > #native-input-fx-panel')&&!!panel,panelVisible:!!panel&&panel.getBoundingClientRect().height>0};})()`);
  assert(strip.present&&strip.enabled,JSON.stringify(strip));
  assert(strip.meter.includes('INPUT METER')&&strip.recMeter.includes('REC METER'),JSON.stringify(strip));
  assert.equal(strip.fxInInput,0,'INPUT mixer/router contains no inline input FX/slot/EQ/Compressor/preset controls');
  assert(strip.panelPresent&&!strip.panelVisible,'input FX panel lives in Effects Controls and starts hidden under track scope');
  const originalInput=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert((await evaluate(`AionNative.request({operation:'setParameter',id:'inputMonitor',value:0})`)).ok,'monitor off parameter for warning fixture');
  let inputState;
  for(let n=0;n<60;++n){inputState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(inputState.inputMonitor===false&&inputState.mixer?.inputs?.[0])break;await delay(50);}
  assert(inputState.inputMonitor===false&&inputState.mixer?.inputs?.[0],'input strip snapshot available');
  if(inputState.mixer.inputs[0].mute){
   await evaluate(`document.getElementById('native-input-mute').click()`);
   for(let n=0;n<60;++n){inputState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(!inputState.mixer.inputs[0].mute)break;await delay(50);}
  }
  assert(!inputState.mixer.inputs[0].mute,'input strip unmuted for warning fixture');
  for(let n=0;n<80;++n){if(await evaluate(`document.getElementById('native-input-capture-warning').textContent.includes('INPUT UNMONITORED BUT RECORDED')`))break;await delay(50);}
  let warning=await evaluate(`({warning:document.getElementById('native-input-capture-warning').textContent,warningHidden:document.getElementById('native-input-capture-warning').hidden,indicator:document.getElementById('native-input-capture-indicator').textContent,indicatorHidden:document.getElementById('native-input-capture-indicator').hidden})`);
  assert(warning.warning.includes('INPUT UNMONITORED BUT RECORDED')&&!warning.warningHidden,JSON.stringify(warning));
  assert(warning.indicator===''&&warning.indicatorHidden,JSON.stringify(warning));
  const originalFader=inputState.mixer.inputs[0].fader;
  await evaluate(`(()=>{const f=document.getElementById('native-input-fader');f.value='0.6';f.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  let faderState;
  for(let n=0;n<60;++n){faderState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(faderState.mixer.inputs[0].fader-0.6)<0.001)break;await delay(50);}
  assert(Math.abs(faderState.mixer.inputs[0].fader-0.6)<0.001,'INPUT fader control reaches native mixer');
  assert((await evaluate(`AionNative.request(${JSON.stringify({operation:'mixer',action:'set',inputId:0,generation:faderState.generation,fader:originalFader})})`)).ok,'restore input fader');
  await evaluate(`document.getElementById('native-input-mute').click()`);
  for(let n=0;n<60;++n){inputState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(inputState.mixer.inputs[0].mute)break;await delay(50);}
  assert(inputState.mixer.inputs[0].mute,'INPUT mute control reaches native mixer');
  for(let n=0;n<80;++n){if(await evaluate(`document.getElementById('native-input-capture-warning').hidden`))break;await delay(50);}
  warning=await evaluate(`({warning:document.getElementById('native-input-capture-warning').textContent,hidden:document.getElementById('native-input-capture-warning').hidden})`);
  assert(warning.hidden&&warning.warning==='','muted unmonitored input hides warning');
  await evaluate(`document.getElementById('native-input-mute').click()`);
  for(let n=0;n<60;++n){inputState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(!inputState.mixer.inputs[0].mute)break;await delay(50);}
  assert(!inputState.mixer.inputs[0].mute,'INPUT mute control unmutes through native mixer');
  for(let n=0;n<80;++n){if(await evaluate(`!document.getElementById('native-input-capture-warning').hidden`))break;await delay(50);}
  await evaluate(`window.savedInputEmit=__JUCE__.backend.emitByBackend;__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result&&message.result.masterRecordState!==undefined)message.result.masterRecordState='recording';payload=JSON.stringify(message);}return window.savedInputEmit.call(this,event,payload);}`);
  for(let n=0;n<80;++n){if(await evaluate(`!document.getElementById('native-input-capture-indicator').hidden`))break;await delay(50);}
  await delay(200);
  warning=await evaluate(`({warning:document.getElementById('native-input-capture-warning').textContent,warningHidden:document.getElementById('native-input-capture-warning').hidden,indicator:document.getElementById('native-input-capture-indicator').textContent,indicatorHidden:document.getElementById('native-input-capture-indicator').hidden})`);
  assert(warning.warning.includes('INPUT UNMONITORED BUT RECORDED')&&warning.warning.includes('active master take')&&!warning.warningHidden,JSON.stringify(warning));
  assert(warning.indicator.includes('CAPTURE')&&warning.indicator.includes('unmonitored input')&&!warning.indicatorHidden,JSON.stringify(warning));
  await evaluate(`__JUCE__.backend.emitByBackend=window.savedInputEmit;delete window.savedInputEmit;`);
  const originalTap=inputState.mixer.inputs[0].loopCaptureTap;
  assert(originalTap==='wet'||originalTap==='dry','input strip snapshot exposes loop capture tap');
  await evaluate(`(()=>{const t=document.getElementById('native-input-loop-tap');t.focus();t.value='dry';t.dispatchEvent(new Event('change',{bubbles:true}));})()`);
  let tapState;
  for(let n=0;n<60;++n){tapState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(tapState.mixer?.inputs?.[0]?.loopCaptureTap==='dry')break;await delay(50);}
  assert.equal(tapState.mixer.inputs[0].loopCaptureTap,'dry','INPUT loop capture selector reaches native mixer');
  assert(await evaluate(`document.getElementById('native-input-loop-tap').value==='dry'&&document.activeElement===document.getElementById('native-input-loop-tap')`),'Focused DRY selection is retained in the GUI');
  await evaluate(`(()=>{const t=document.getElementById('native-input-loop-tap');t.value='wet';t.dispatchEvent(new Event('change',{bubbles:true}));t.blur();})()`);
  let wetTapState;
  for(let n=0;n<60;++n){wetTapState=await evaluate(`AionNative.request({operation:'snapshot'})`);if(wetTapState.mixer?.inputs?.[0]?.loopCaptureTap==='wet')break;await delay(50);}
  assert.equal(wetTapState.mixer.inputs[0].loopCaptureTap,'wet','INPUT loop capture selector restores WET');
  for(let n=0;n<60;++n){if(await evaluate(`document.getElementById('native-input-loop-tap').value==='wet'`))break;await delay(50);}
  assert.equal(await evaluate(`document.getElementById('native-input-loop-tap').value`),'wet','restored WET tap is shown after polling');
  assert((await evaluate(`AionNative.request({operation:'setParameter',id:'inputMonitor',value:${originalInput.inputMonitor?1:0}})`)).ok,'restore input monitor parameter');
  // Effects Controls owns input FX editing in a per-input tab: the controls
  // are absent from the INPUT mixer, hidden under track scope, visible only
  // after selecting the actual InputId 0 tab, and selecting the tab sends no
  // native track-selection or FX command.
  {
   const scopeBefore=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const scopeDom=await evaluate(`(()=>{const tab=document.getElementById('native-fx-tab-input-0'),panel=document.getElementById('native-input-fx-panel'),eq=document.getElementById('native-eq-enabled')?.closest('.retro-module'),input=document.getElementById('inputTracksContainer');if(!tab||!panel)return {found:false};const initial={panelVisible:panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0};tab.focus();tab.click();const active={focused:document.activeElement===tab,label:tab.textContent.trim(),active:tab.classList.contains('active'),scope:tab.dataset.fxScope,inputId:tab.dataset.inputId,panelVisible:panel.getBoundingClientRect().height>0,panelScope:panel.dataset.fxScope,panelInputId:panel.dataset.inputId,title:document.getElementById('native-input-fx-title')?.textContent||'',header:panel.querySelector('.module-header')?.textContent||'',eqVisible:!!eq&&eq.getBoundingClientRect().height>0,controls:['native-input-fx-slot','native-input-eq-enabled','native-input-eq-p1Gain','native-input-fx-preset','native-input-eq-reset-flat','native-input-eq-clear-slot','native-input-compressor-enabled','native-input-compressor-preset','native-input-compressor-threshold','native-input-compressor-gain','native-input-delay-enabled','native-input-delay-preset','native-input-delay-time','native-input-delay-mix','native-input-delay-sync','native-input-drive-enabled','native-input-drive-preset','native-input-drive-amount','native-input-drive-mix','native-input-reverb-enabled','native-input-reverb-preset','native-input-reverb-volume','native-input-reverb-mix','native-input-dusk-enabled','native-input-dusk-preset','native-input-dusk-time','native-input-dusk-grainMix'].map(id=>{const e=document.getElementById(id);return {id,exists:!!e,inPanel:!!e&&panel.contains(e),inInput:!!e&&!!input.querySelector('#'+id),visible:!!e&&e.getBoundingClientRect().height>0};})};return {found:true,initial,active,tabCount:document.querySelectorAll('#fx-tabs-container .tab-btn').length,tabIsLast:document.querySelector('#fx-tabs-container .tab-btn:last-child')===tab};})()`);
   assert(scopeDom.found,'actual InputId 0 Effects Controls tab exists');
   assert.equal(scopeDom.tabCount,21,'Effects Controls has 20 loop tabs plus one actual input tab');
   assert(scopeDom.tabIsLast,'input tab is appended after existing loop tabs');
   assert(!scopeDom.initial.panelVisible&&scopeDom.initial.eqVisible,'track scope hides input FX panel and shows loop track effects');
   assert(scopeDom.active.focused&&scopeDom.active.active&&scopeDom.active.label==='INPUT 0'&&scopeDom.active.scope==='input'&&scopeDom.active.inputId==='0','input tab exposes clear input scope and focus');
   assert(scopeDom.active.panelVisible&&scopeDom.active.panelScope==='input'&&scopeDom.active.panelInputId==='0','selected input tab shows the input-scope FX panel');
   assert(scopeDom.active.title.includes('INPUT 0')&&scopeDom.active.title.includes('InputId 0')&&scopeDom.active.header.includes('NOT LOOP TRACK FX'),'input FX panel header identifies InputId 0 and separates it from loop track FX');
   assert(!scopeDom.active.eqVisible,'selected input tab hides loop track effect modules');
   assert(scopeDom.active.controls.every(control=>control.exists&&control.inPanel&&!control.inInput&&control.visible),'input FX controls exist only inside the visible selected input Effects Controls panel: '+JSON.stringify(scopeDom.active.controls));
   await delay(200);
   const scopeAfter=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.equal(scopeAfter.midi.eqTrack,scopeBefore.midi.eqTrack,'selecting the input tab does not change the selected loop track');
   assert.equal(scopeAfter.midi.revision,scopeBefore.midi.revision,'selecting the input tab sends no native eqTrack selection');
   assert.equal(scopeAfter.lastRequestId,scopeBefore.lastRequestId,'selecting the input tab sends no mixer or transport command');
   // Track tabs restore track scope without touching input FX state; returning
   // to the input tab restores the hidden input editor.
   const fxBeforeSwitch=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await evaluate(`document.querySelector('#fx-tabs-container button:nth-child(1)').click()`);
   for(let n=0;n<60;++n){if(await evaluate(`!document.getElementById('native-input-fx-panel').getBoundingClientRect().height&&document.getElementById('native-eq-enabled')?.closest('.retro-module')?.getBoundingClientRect().height>0`))break;await delay(50);}
   const trackScope=await evaluate(`({panelVisible:document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0,eqVisible:document.getElementById('native-eq-enabled').closest('.retro-module').getBoundingClientRect().height>0,active:[...document.querySelectorAll('#fx-tabs-container .tab-btn')].filter(b=>b.classList.contains('active')).map(b=>b.textContent.trim())})`);
   assert(!trackScope.panelVisible&&trackScope.eqVisible&&JSON.stringify(trackScope.active)===JSON.stringify(['Loop 1']),'loop tab restores track scope visibility and active tab: '+JSON.stringify(trackScope));
   await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
   await delay(100);
   const fxAfterSwitch=await evaluate(`AionNative.request({operation:'snapshot'})`);
   assert.deepEqual(fxAfterSwitch.mixer.inputs[0].fxSlots||[],fxBeforeSwitch.mixer.inputs[0].fxSlots||[],'switching between input and track tabs preserves input FX slots');
   assert(fxAfterSwitch.mixer.inputs[0].fader===fxBeforeSwitch.mixer.inputs[0].fader&&fxAfterSwitch.mixer.inputs[0].trim===fxBeforeSwitch.mixer.inputs[0].trim,'switching tabs preserves input router state');
   assert(await evaluate(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0`),'returning to the input tab shows the input editor again');
  }
   const beforeEq=await evaluate(`AionNative.request({operation:'snapshot'})`);
  const originalEq=beforeEq.mixer.inputs[0].fxSlots?.find(s=>s.slot===0);
  try{
   assert((await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:0,generation:s.generation,backend:'empty'});})()`)).ok,'Input EQ test establishes an empty baseline');
   for(let n=0;n<60;++n){if(await evaluate(`!document.getElementById('native-input-eq-enabled').checked&&document.getElementById('native-input-eq-p1Gain').value==='0'`))break;await delay(50);}
   await evaluate(`(()=>{const e=document.getElementById('native-input-eq-enabled');e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));const g=document.getElementById('native-input-eq-p1Gain');g.focus();g.value='-6';g.dispatchEvent(new Event('input',{bubbles:true}));})()`);
   let inputEqState,display;
   for(let n=0;n<60;++n){
    inputEqState=await evaluate(`AionNative.request({operation:'snapshot'})`);
    display=await evaluate(`document.getElementById('native-input-eq-p1Gain-value').textContent`);
    const e=inputEqState.mixer.inputs[0].fxSlots?.find(s=>s.slot===0);
    if(e?.enabled&&e.parameters.p1Gain===-6&&display==='-6.0')break;
    await delay(50);
   }
   const activeEq=inputEqState.mixer.inputs[0].fxSlots?.find(s=>s.slot===0);
   assert(activeEq?.enabled&&activeEq.backend==='native:eq'&&activeEq.parameters.p1Gain===-6,'Actual input EQ controls share accepted native state');
   assert.equal(display,'-6.0','Input EQ gain stays visible while editing');
  }finally{
   await evaluate(`document.getElementById('native-input-eq-p1Gain').blur()`);
   const eqRestored=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:0,generation:s.generation,...${JSON.stringify(originalEq?{backend:originalEq.backend,enabled:originalEq.enabled,parameters:originalEq.parameters}:{backend:'empty'})}});})()`);
   assert(eqRestored.ok,'Input EQ test state restored');
  }
  // Actual four-placement Input FX selector through the real WebView2 DOM:
  // selector-only changes send no request, each placement owns its parameters
  // and bypass state, edits target the selected slot with exact generation-
  // bound requests, selecting a slot keeps preset selection, and reload resets
  // the local edited slot to slot 0 while restoring from native state.
  {
   const slotOriginalSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const slotOriginal=slotOriginalSnap.mixer?.inputs?.[0]?.fxSlots||[];
   const eqParamNames=['lcFreq','lsFreq','lsGain','p1Freq','p1Gain','p1Q','p2Freq','p2Gain','p2Q','p3Freq','p3Gain','p3Q','p4Freq','p4Gain','p4Q','p5Freq','p5Gain','p5Q','p6Freq','p6Gain','p6Q','hsFreq','hsGain','hcFreq'];
   const eqDefaults={lcFreq:20,lsFreq:100,lsGain:0,p1Freq:1000,p1Gain:0,p1Q:.707,p2Freq:500,p2Gain:0,p2Q:.707,p3Freq:1000,p3Gain:0,p3Q:.707,p4Freq:2000,p4Gain:0,p4Q:.707,p5Freq:4000,p5Gain:0,p5Q:.707,p6Freq:8000,p6Gain:0,p6Q:.707,hsFreq:5000,hsGain:0,hcFreq:20000};
   const normalizeSlots=list=>(list||[]).filter(fx=>fx.backend&&fx.backend!=='empty').map(fx=>({slot:fx.slot,backend:fx.backend,enabled:fx.enabled,parameters:Object.fromEntries(eqParamNames.map(name=>[name,fx.parameters?.[name]]))})).sort((a,b)=>a.slot-b.slot);
   const slotUi=()=>evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot'),names=${JSON.stringify(eqParamNames)};const ui={slot:s.value,options:[...s.options].map(o=>[o.value,o.textContent]),disabled:s.disabled,focused:document.activeElement===s,enabled:el('native-input-eq-enabled').checked,lcFreq:Number(el('native-input-eq-lcFreq').value),p1Freq:Number(el('native-input-eq-p1Freq').value),p1Gain:Number(el('native-input-eq-p1Gain').value),hcFreq:Number(el('native-input-eq-hcFreq').value),lcText:el('native-input-eq-lcFreq-value').textContent,freqText:el('native-input-eq-p1Freq-value').textContent,gainText:el('native-input-eq-p1Gain-value').textContent,hcText:el('native-input-eq-hcFreq-value').textContent,preset:el('native-input-fx-preset').value,presetFocused:document.activeElement?.id==='native-input-fx-preset',reset:el('native-input-eq-reset-flat')?.textContent,resetLabel:el('native-input-eq-reset-flat')?.getAttribute('aria-label'),resetDisabled:el('native-input-eq-reset-flat')?.disabled,clear:el('native-input-eq-clear-slot')?.textContent,clearLabel:el('native-input-eq-clear-slot')?.getAttribute('aria-label'),clearDisabled:el('native-input-eq-clear-slot')?.disabled,active:document.activeElement?.id||'',values:{},texts:{}};for(const name of names){ui.values[name]=Number(el('native-input-eq-'+name).value);ui.texts[name]=el('native-input-eq-'+name+'-value').textContent;}return ui;})()`);
   const slotNative=async()=>{const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);return {snap,slots:normalizeSlots(snap.mixer?.inputs?.[0]?.fxSlots)};};
   const setSlot=async(slot,fields)=>{
    const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(fields)}});})()`);
    assert(reply.ok,'slot fixture accepted: '+JSON.stringify(reply));
   };
   const clearSlot=async slot=>setSlot(slot,{backend:'empty'});
   const waitSlotUi=async(predicate,label)=>{let dom,native;for(let n=0;n<180;++n){dom=await slotUi();native=await slotNative();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native:native.slots}));};
   const editRemainingEq=async(slot,name,value,display)=>{
    const before=await slotNative(),beforeSlot=before.slots.find(fx=>fx.slot===slot);
    const expected={...beforeSlot,parameters:{...beforeSlot.parameters,[name]:Number(value)}};
    await evaluate(`(()=>{window.slotFxRequests.calls.length=0;const c=document.getElementById('native-input-eq-${name}');c.focus();c.value='${value}';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    await waitSlotUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===slot),others=native.slots.filter(fx=>fx.slot!==slot);
     return dom.slot===String(slot)&&dom.active==='native-input-eq-'+name&&dom.texts[name]===display&&JSON.stringify(changed)===JSON.stringify(expected)&&JSON.stringify(others)===JSON.stringify(before.slots.filter(fx=>fx.slot!==slot));
    },'remaining EQ control '+name+' edits only slot '+slot);
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one remaining EQ request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:slot,generation:before.snap.generation,backend:'native:eq',parameters:{[name]:Number(value)}},'remaining EQ control '+name+' sends the exact changed-field request');
   };
   const slotPrefix='UI SLOT '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   let slotPresetId=null;
   try{
    for(let slot=0;slot<4;++slot)await clearSlot(slot);
    const slot1Params={lcFreq:20,lsFreq:120,lsGain:3,p1Freq:2000,p1Gain:6,p1Q:1.2,p2Freq:600,p2Gain:-2,p2Q:0.8,p3Freq:950,p3Gain:1.5,p3Q:2.4,p4Freq:2200,p4Gain:-3.5,p4Q:0.7,p5Freq:4300,p5Gain:4.5,p5Q:1.1,p6Freq:7900,p6Gain:-1,p6Q:1.6,hsFreq:4600,hsGain:-4.5,hcFreq:20000};
    const slot3Params={lcFreq:30,lsFreq:160,lsGain:-2,p1Freq:250,p1Gain:-9,p1Q:2.1,p2Freq:420,p2Gain:3,p2Q:1.4,p3Freq:1100,p3Gain:-1,p3Q:0.9,p4Freq:1800,p4Gain:2,p4Q:2.2,p5Freq:3800,p5Gain:-2.5,p5Q:3.1,p6Freq:8600,p6Gain:1.5,p6Q:0.6,hsFreq:5400,hsGain:2.5,hcFreq:19000};
    await setSlot(1,{backend:'native:eq',enabled:false,parameters:slot1Params});
    await setSlot(3,{backend:'native:eq',enabled:true,parameters:slot3Params});
    const initial=await waitSlotUi((dom,native)=>dom.slot==='0'&&dom.options.length===4&&dom.options.every((option,index)=>option[0]===String(index)&&option[1]==='FX '+(index+1))&&!dom.disabled&&!dom.enabled&&dom.p1Freq===1000&&dom.p1Gain===0&&dom.lcFreq===20&&dom.hcFreq===20000&&dom.gainText==='0.0'&&dom.freqText==='1000'&&dom.values.lsFreq===100&&dom.values.lsGain===0&&dom.values.p2Freq===500&&dom.values.p3Freq===1000&&dom.values.p4Freq===2000&&dom.values.p5Freq===4000&&dom.values.p6Freq===8000&&dom.values.hsFreq===5000&&dom.values.hsGain===0&&dom.texts.p1Q==='0.71'&&dom.texts.p2Q==='0.71'&&dom.texts.p3Q==='0.71'&&dom.texts.p4Q==='0.71'&&dom.texts.p5Q==='0.71'&&dom.texts.p6Q==='0.71'&&dom.reset==='RESET FLAT'&&dom.resetLabel==='Reset selected input EQ slot to flat defaults'&&!dom.resetDisabled&&dom.clear==='CLEAR SLOT'&&dom.clearLabel==='Clear selected input FX slot to empty'&&!dom.clearDisabled&&native.slots.length===2,'slot selector defaults to empty slot 0 with enabled RESET FLAT and CLEAR SLOT actions');
    const baseline=initial.native.slots;
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.slotFxRequests={calls:[],restore(){b.emitEvent=original;delete window.slotFxRequests;}};b.emitEvent=function(name,message){if(name==='__juce__invoke'){const request=message?.params?.[0];if(request?.operation==='mixer'&&request.action==='fx'){const {_aionSession,...clean}=request;window.slotFxRequests.calls.push(clean);}}return original.call(this,name,message);};})()`);
    const focusSlot=async slot=>{
     const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.focus();s.value='${slot}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
     assert(focused,'slot selector keeps focus while choosing placement '+slot);
    };
    await focusSlot(1);
    const bypassed=await waitSlotUi((dom,native)=>dom.slot==='1'&&dom.focused&&!dom.enabled&&dom.p1Freq===2000&&dom.p1Gain===6&&dom.lcFreq===20&&dom.hcFreq===20000&&dom.gainText==='6.0'&&dom.freqText==='2000'&&eqParamNames.every(name=>dom.values[name]===slot1Params[name]||(name.endsWith('Q')&&dom.texts[name]===slot1Params[name].toFixed(2)))&&dom.texts.lsGain==='3.0'&&dom.texts.hsGain==='-4.5'&&dom.texts.hsFreq==='4600','selected bypassed occupied slot displays its own native controls');
    assert.deepEqual(bypassed.native.slots,baseline,'selecting a bypassed slot changes no native slot');
    assert.equal(await evaluate(`window.slotFxRequests.calls.length`),0,'selecting a slot sends no native request');
    await focusSlot(3);
    const active=await waitSlotUi((dom,native)=>dom.slot==='3'&&dom.focused&&dom.enabled&&dom.p1Freq===250&&dom.p1Gain===-9&&dom.lcFreq===30&&dom.hcFreq===19000&&dom.gainText==='-9.0'&&dom.freqText==='250'&&eqParamNames.every(name=>dom.values[name]===slot3Params[name]||(name.endsWith('Q')&&dom.texts[name]===slot3Params[name].toFixed(2)))&&dom.texts.lsGain==='-2.0'&&dom.texts.hsGain==='2.5'&&dom.texts.hsFreq==='5400','selected enabled slot displays its own native parameters');
    assert.deepEqual(active.native.slots,baseline,'selecting an enabled slot changes no native slot');
    assert.equal(await evaluate(`window.slotFxRequests.calls.length`),0,'switching occupied slots sends no native request');
    await focusSlot(2);
    const empty=await waitSlotUi((dom,native)=>dom.slot==='2'&&dom.focused&&!dom.enabled&&dom.p1Freq===1000&&dom.p1Gain===0&&dom.lcFreq===20&&dom.hcFreq===20000&&dom.gainText==='0.0'&&dom.freqText==='1000'&&dom.values.lsFreq===100&&dom.values.p2Freq===500&&dom.values.p6Freq===8000&&dom.values.hsFreq===5000&&dom.values.hsGain===0&&dom.texts.p1Q==='0.71'&&dom.texts.p6Q==='0.71'&&dom.texts.hsGain==='0.0','selected empty slot displays native defaults');
    assert.deepEqual(empty.native.slots,baseline,'selecting an empty slot changes no native slot');
    assert.equal(await evaluate(`window.slotFxRequests.calls.length`),0,'switching to an empty slot sends no native request');
    // Empty slot parameter edit creates only that slot via the exact request.
    await focusSlot(0);
    await waitSlotUi(dom=>dom.slot==='0'&&dom.p1Freq===1000&&dom.p1Gain===0,'select empty slot 0 for creation');
    const beforeEmptyEdit=await slotNative();
    await evaluate(`(()=>{window.slotFxRequests.calls.length=0;const c=document.getElementById('native-input-eq-p1Freq');c.focus();c.value='1500';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const created=await waitSlotUi((dom,native)=>{
     const slots=native.slots,added=slots.find(fx=>fx.slot===0),others=slots.filter(fx=>fx.slot!==0);
     return added?.backend==='native:eq'&&!added.enabled&&added.parameters.lcFreq===20&&added.parameters.p1Freq===1500&&added.parameters.p1Gain===0&&added.parameters.hcFreq===20000&&added.parameters.lsFreq===100&&added.parameters.lsGain===0&&added.parameters.p2Freq===500&&added.parameters.p3Freq===1000&&added.parameters.p4Freq===2000&&added.parameters.p5Freq===4000&&added.parameters.p6Freq===8000&&added.parameters.hsFreq===5000&&added.parameters.hsGain===0&&JSON.stringify(others)===JSON.stringify(baseline)&&dom.slot==='0'&&dom.p1Freq===1500&&dom.freqText==='1500'&&dom.texts.p2Q==='0.71'&&!dom.enabled;
    },'empty selected slot parameter edit creates only that slot');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one slot fx request, got '+window.slotFxRequests.calls.length)})()`);
    const emptyEditRequest=await evaluate(`window.slotFxRequests.calls[0]`);
    assert.deepEqual(emptyEditRequest,{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeEmptyEdit.snap.generation,backend:'native:eq',parameters:{p1Freq:1500}},'empty selected slot sends the exact generation-bound parameter request');
    const afterEmptyEdit=created.native.slots;
    // Occupied bypassed slot enable toggle targets slot 1 and preserves params.
    await focusSlot(1);
    await waitSlotUi(dom=>dom.slot==='1'&&!dom.enabled&&dom.p1Freq===2000&&dom.p1Gain===6,'show bypassed slot 1 before enabling');
    const beforeSlot1=await slotNative();
    await evaluate(`(()=>{window.slotFxRequests.calls.length=0;const e=document.getElementById('native-input-eq-enabled');e.focus();e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const slot1Enabled=await waitSlotUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===1),others=native.slots.filter(fx=>fx.slot!==1);
     return changed?.enabled===true&&changed.parameters.lcFreq===20&&changed.parameters.p1Freq===2000&&changed.parameters.p1Gain===6&&changed.parameters.hcFreq===20000&&JSON.stringify(others)===JSON.stringify(beforeSlot1.slots.filter(fx=>fx.slot!==1))&&dom.slot==='1'&&dom.enabled;
    },'bypassed slot enable toggle changes only slot 1');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one slot enable request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:1,generation:beforeSlot1.snap.generation,backend:'native:eq',enabled:true},'bypassed slot enable sends the exact generation-bound request');
    // Occupied enabled slot parameter edit targets slot 3 and preserves other slots.
    await focusSlot(3);
    await waitSlotUi(dom=>dom.slot==='3'&&dom.enabled&&dom.p1Freq===250&&dom.p1Gain===-9,'show enabled slot 3 before editing');
    const beforeSlot3=await slotNative();
    await evaluate(`(()=>{window.slotFxRequests.calls.length=0;const c=document.getElementById('native-input-eq-p1Gain');c.focus();c.value='-2.5';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const slot3Edited=await waitSlotUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===3),others=native.slots.filter(fx=>fx.slot!==3);
     return changed?.enabled===true&&changed.parameters.p1Gain===-2.5&&changed.parameters.p1Freq===250&&changed.parameters.lcFreq===30&&changed.parameters.hcFreq===19000&&JSON.stringify(others)===JSON.stringify(beforeSlot3.slots.filter(fx=>fx.slot!==3))&&dom.slot==='3'&&dom.p1Gain===-2.5&&dom.gainText==='-2.5';
    },'occupied slot parameter edit changes only slot 3');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one slot parameter request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:3,generation:beforeSlot3.snap.generation,backend:'native:eq',parameters:{p1Gain:-2.5}},'occupied selected slot sends the exact generation-bound parameter request');
    const afterSlot3Edit=slot3Edited.native.slots;
    for(const [name,value,display] of [['p2Freq','430','430'],['lsFreq','170','170'],['p3Q','2.75','2.75'],['hsFreq','6200','6200'],['hsGain','-3.5','-3.5']])
     await editRemainingEq(3,name,value,display);
    // Selecting another slot keeps an already-selected preset and does not
    // mutate the chain.
    const savedPreset=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'savePreset',inputId:0,name:${JSON.stringify(slotPrefix+'Keep')},generation:s.generation});})()`);
    assert(savedPreset.ok&&savedPreset.preset?.id,'slot preset retention fixture saved');
    slotPresetId=Number(savedPreset.preset.id);
    for(let n=0;n<120;++n){if(await evaluate(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value==='${slotPresetId}')`))break;await delay(50);}
    const presetFocused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-preset');s.focus();s.value='${slotPresetId}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(presetFocused,'preset selector keeps focus while applying the retention fixture');
    let presetApplied=false;
    for(let n=0;n<160;++n){
     const state=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');return {value:p.value,focused:document.activeElement===p};})()`);
     if(state.value===String(slotPresetId)&&state.focused){presetApplied=true;break;}
     await delay(50);
    }
    assert(presetApplied,'retention preset is selected and focused before switching slots');
    const beforePresetSwitch=await slotNative();
    await evaluate(`window.slotFxRequests.calls.length=0`);
    await focusSlot(1);
    await waitSlotUi((dom,native)=>dom.slot==='1'&&dom.focused&&dom.enabled&&dom.p1Freq===2000&&dom.p1Gain===6&&JSON.stringify(native.slots)===JSON.stringify(beforePresetSwitch.slots),'slot switch shows selected slot and keeps chain');
    assert.equal(await evaluate(`document.getElementById('native-input-fx-preset').value`),String(slotPresetId),'selecting a slot does not clear the selected preset');
    assert.equal(await evaluate(`window.slotFxRequests.calls.length`),0,'selecting a slot sends no slot mutation request');
    await editRemainingEq(1,'hsGain','-3.5','-3.5');
    let presetCleared=false;
    for(let n=0;n<120;++n){if(await evaluate(`document.getElementById('native-input-fx-preset').value===''`)){presetCleared=true;break;}await delay(50);}
    assert(presetCleared,'real edit of a remaining EQ control clears the selected preset');
    assert.equal(await evaluate(`document.activeElement.id`),'native-input-eq-hsGain','focused remaining EQ control keeps focus while editing');
    // RESET FLAT on the selected placement: exact generation-bound request with
    // the 24 native EQ defaults, preset selection cleared, focus preserved and
    // every other placement untouched. Apply the stored preset first so the
    // reset's preset-clearing behavior starts from a selected preset.
    const presetRefocus=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${slotPresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(presetRefocus,'preset selector keeps focus while applying the RESET FLAT fixture');
    await waitSlotUi((dom,native)=>dom.preset===String(slotPresetId)&&dom.presetFocused&&JSON.stringify(native.slots)===JSON.stringify(beforePresetSwitch.slots),'stored preset reapplied before RESET FLAT on selected slot 1');
    const beforeReset1=await slotNative();
    const resetFocused=await evaluate(`(()=>{const b=document.getElementById('native-input-eq-reset-flat');b.focus();window.slotFxRequests.calls.length=0;return document.activeElement===b;})()`);
    assert(resetFocused,'RESET FLAT action can take focus before activation');
    await evaluate(`document.getElementById('native-input-eq-reset-flat').click()`);
    const reset1=await waitSlotUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===1),others=native.slots.filter(fx=>fx.slot!==1);
     return dom.slot==='1'&&dom.active==='native-input-eq-reset-flat'&&dom.preset===''&&dom.texts.lcFreq==='20'&&dom.texts.hcFreq==='20000'&&dom.texts.p1Q==='0.71'&&dom.gainText==='0.0'&&dom.freqText==='1000'&&eqParamNames.every(name=>name.endsWith('Q')?dom.texts[name]===eqDefaults[name].toFixed(2):dom.values[name]===eqDefaults[name])&&changed?.slot===1&&changed.backend==='native:eq'&&changed.enabled===true&&eqParamNames.every(name=>changed.parameters[name]===Math.fround(eqDefaults[name]))&&JSON.stringify(others)===JSON.stringify(beforeReset1.slots.filter(fx=>fx.slot!==1));
    },'RESET FLAT restores selected slot 1 to flat native defaults, clears preset selection, preserves focus and leaves other slots unchanged');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one RESET FLAT request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:1,generation:beforeReset1.snap.generation,backend:'native:eq',parameters:eqDefaults},'RESET FLAT sends one exact generation-bound native:eq request with all 24 native defaults');
    assert.equal(reset1.dom.preset,'','RESET FLAT clears the selected preset in the actual DOM');
    assert.equal(reset1.dom.active,'native-input-eq-reset-flat','RESET FLAT keeps focus after native polling');
    // Same action on the empty selected placement slot 2: creates its native
    // defaults while a focused EQ control retains focus and slot ownership.
    await focusSlot(2);
    await waitSlotUi(dom=>dom.slot==='2'&&dom.focused&&!dom.enabled&&dom.p1Freq===1000&&dom.p1Gain===0,'empty slot 2 selected before RESET FLAT');
    assert.equal(await evaluate(`window.slotFxRequests.calls.length`),1,'selecting slot 2 sends no extra request');
    const beforeReset2=await slotNative();
    const sliderFocused=await evaluate(`(()=>{const c=document.getElementById('native-input-eq-p1Freq');c.focus();window.slotFxRequests.calls.length=0;return document.activeElement===c;})()`);
    assert(sliderFocused,'focused EQ control ready before RESET FLAT on empty placement');
    await evaluate(`document.getElementById('native-input-eq-reset-flat').click()`);
    const reset2=await waitSlotUi((dom,native)=>{
     const added=native.slots.find(fx=>fx.slot===2),others=native.slots.filter(fx=>fx.slot!==2);
     return dom.slot==='2'&&dom.active==='native-input-eq-p1Freq'&&added?.slot===2&&added.backend==='native:eq'&&added.enabled===false&&eqParamNames.every(name=>added.parameters[name]===Math.fround(eqDefaults[name])&&(name.endsWith('Q')?dom.texts[name]===eqDefaults[name].toFixed(2):dom.values[name]===eqDefaults[name]))&&JSON.stringify(others)===JSON.stringify(beforeReset2.slots);
    },'RESET FLAT on selected empty slot 2 creates flat defaults, preserves focused EQ control and leaves other slots unchanged');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one empty-slot RESET FLAT request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:2,generation:beforeReset2.snap.generation,backend:'native:eq',parameters:eqDefaults},'RESET FLAT on empty selected placement sends the exact selected-slot request with 24 native defaults');
    assert.equal(reset2.dom.active,'native-input-eq-p1Freq','RESET FLAT preserves focused EQ slider ownership');
    // CLEAR SLOT on the selected placement: exact generation-bound empty
    // backend request, preset selection cleared, focus preserved, other slots
    // untouched and the cleared placement returns to the empty/bypassed state.
    const presetForClear=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${slotPresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(presetForClear,'preset selector keeps focus while applying the CLEAR SLOT fixture');
    await waitSlotUi((dom,native)=>dom.preset===String(slotPresetId)&&dom.presetFocused&&native.slots.some(fx=>fx.slot===1&&fx.enabled)&&!native.slots.some(fx=>fx.slot===2),'stored preset reapplied before CLEAR SLOT on selected slot 1');
    await focusSlot(1);
    await waitSlotUi(dom=>dom.slot==='1'&&dom.focused&&dom.enabled&&dom.p1Freq===2000&&dom.p1Gain===6,'occupied enabled slot 1 selected with preset selection before CLEAR SLOT');
    const beforeClear1=await slotNative();
    assert.equal(await evaluate(`document.getElementById('native-input-fx-preset').value`),String(slotPresetId),'CLEAR SLOT fixture retains the selected preset before activation');
    const clearFocused=await evaluate(`(()=>{const b=document.getElementById('native-input-eq-clear-slot');b.focus();window.slotFxRequests.calls.length=0;return document.activeElement===b;})()`);
    assert(clearFocused,'CLEAR SLOT action can take focus before activation');
    await evaluate(`document.getElementById('native-input-eq-clear-slot').click()`);
    const cleared1=await waitSlotUi((dom,native)=>{
     const others=native.slots.filter(fx=>fx.slot!==1);
     return dom.slot==='1'&&dom.active==='native-input-eq-clear-slot'&&dom.preset===''&&!dom.enabled&&dom.clear==='CLEAR SLOT'&&!dom.clearDisabled
      &&dom.texts.lcFreq==='20'&&dom.texts.hcFreq==='20000'&&dom.texts.p1Q==='0.71'&&dom.gainText==='0.0'&&dom.freqText==='1000'
      &&eqParamNames.every(name=>name.endsWith('Q')?dom.texts[name]===eqDefaults[name].toFixed(2):dom.values[name]===eqDefaults[name])
      &&!native.slots.some(fx=>fx.slot===1)&&JSON.stringify(others)===JSON.stringify(beforeClear1.slots.filter(fx=>fx.slot!==1));
    },'CLEAR SLOT returns selected slot 1 to empty/bypassed state, clears preset selection, preserves focus and leaves other slots unchanged');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one CLEAR SLOT request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:1,generation:beforeClear1.snap.generation,backend:'empty'},'CLEAR SLOT sends one exact generation-bound empty backend request for selected slot 1');
    assert.equal(cleared1.dom.preset,'','CLEAR SLOT clears the selected preset in the actual DOM');
    assert.equal(cleared1.dom.active,'native-input-eq-clear-slot','CLEAR SLOT keeps focus after native polling');
    await focusSlot(0);
    await waitSlotUi(dom=>dom.slot==='0'&&dom.focused&&!dom.enabled&&dom.p1Freq===1500,'bypassed occupied slot 0 selected before CLEAR SLOT');
    const beforeClear0=await slotNative();
    const sliderBeforeClear=await evaluate(`(()=>{const c=document.getElementById('native-input-eq-p1Freq');c.focus();window.slotFxRequests.calls.length=0;return document.activeElement===c;})()`);
    assert(sliderBeforeClear,'focused EQ control ready before CLEAR SLOT on another placement');
    await evaluate(`document.getElementById('native-input-eq-clear-slot').click()`);
    const cleared0=await waitSlotUi((dom,native)=>{
     const others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-eq-p1Freq'&&!dom.enabled&&dom.p1Freq===1500&&dom.p1Gain===0&&dom.lcFreq===20&&dom.hcFreq===20000&&dom.freqText==='1500'&&dom.gainText==='0.0'
      &&!native.slots.some(fx=>fx.slot===0)&&JSON.stringify(others)===JSON.stringify(beforeClear0.slots.filter(fx=>fx.slot!==0));
    },'CLEAR SLOT on selected slot 0 clears only that placement and preserves focused EQ control local value');
    await evaluate(`window.slotFxRequests.calls.length===1||(()=>{throw Error('expected one second CLEAR SLOT request, got '+window.slotFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.slotFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeClear0.snap.generation,backend:'empty'},'CLEAR SLOT on selected bypassed placement sends the exact generation-bound request for slot 0');
    assert.equal(cleared0.dom.active,'native-input-eq-p1Freq','CLEAR SLOT preserves focused EQ slider ownership');
    await evaluate(`document.getElementById('native-input-eq-p1Freq').blur()`);
    const cleared0Default=await waitSlotUi((dom,native)=>{
     const others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&!dom.enabled&&dom.p1Freq===1000&&dom.p1Gain===0&&dom.lcFreq===20&&dom.hcFreq===20000&&dom.freqText==='1000'&&dom.gainText==='0.0'
      &&eqParamNames.every(name=>name.endsWith('Q')?dom.texts[name]===eqDefaults[name].toFixed(2):dom.values[name]===eqDefaults[name])
      &&!native.slots.some(fx=>fx.slot===0)&&JSON.stringify(others)===JSON.stringify(beforeClear0.slots.filter(fx=>fx.slot!==0));
    },'CLEAR SLOT empty/bypassed defaults display after focused control blur');
    assert.equal(await evaluate(`window.slotFxRequests.calls.length`),1,'blurring the cleared focused control sends no extra native request');
    console.log('PASS: actual WebView2 INPUT CLEAR SLOT sends exact empty backend requests to the selected placement, clears preset selection, preserves focus/other slots and restores empty/bypassed state');
    console.log('PASS: actual WebView2 INPUT RESET FLAT sends exact model defaults to the selected placement, clears preset selection, preserves focus/other slots and handles occupied and empty placements');
    console.log('PASS: actual WebView2 four-slot Input FX selector displays native per-slot state, targets exact slots with generation-bound requests, preserves other slots/preset selection and handles empty/bypassed/occupied placements');
    console.log('PASS: actual WebView2 native input EQ exposes all remaining bands/Q/shelves with exact changed-field requests, focus ownership and preset-selection clearing');
   }finally{
    try{await evaluate(`window.slotFxRequests?.restore()`);}catch{}
    try{
     const remaining=await evaluate(`AionNative.request({operation:'snapshot'})`);
     for(const preset of remaining.mixer?.presets||[]){
      if(!String(preset.name).startsWith(slotPrefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${Number(preset.id)},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=slotOriginal.find(fx=>fx.slot===slot);
      const restore=original?{backend:original.backend,enabled:original.enabled,parameters:original.parameters}:{backend:'empty'};
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    for(let n=0;n<80;++n){const now=await slotNative();if(JSON.stringify(now.slots)===JSON.stringify(normalizeSlots(slotOriginal)))break;await delay(50);}
    for(let n=0;n<80;++n){const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(!(snap.mixer?.presets||[]).some(p=>String(p.name).startsWith(slotPrefix)))break;await delay(50);}
    try{await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.value='3';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);}catch{}
    for(let n=0;n<80;++n){if(await evaluate(`document.getElementById('native-input-fx-preset').value===''`))break;await delay(50);}
    assert.equal(await evaluate(`document.getElementById('native-input-fx-preset').value`),'','slot retention fixture preset selection is cleared after deletion');
   }
  }
  // Actual focused INPUT FX preset select through the real WebView2 DOM,
  // production bridge and native processor: save state, rejected native apply,
  // same-option retry, delete state and focused library rebuild/removal.
  {
   const initialPreset=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalSlots=initialPreset.mixer.inputs[0].fxSlots||[];
   const prefix='UI FX '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   const presetLead=prefix+'Lead';
   const presetBass=prefix+'Bass';
   const presetDelete=prefix+'Delete';
   const presetLeadRenamed=prefix+'Lead Ñ Ü';
   const presetProjectFile=path.join(output,'native-ui-smoke-preset-'+Date.now().toString(36)+'.aionp');
   const presetState=()=>evaluate(`(()=>{const s=document.getElementById('native-input-fx-preset'),d=document.getElementById('native-input-fx-preset-delete'),r=document.getElementById('native-input-fx-preset-rename'),u=document.getElementById('native-input-fx-preset-duplicate'),mu=document.getElementById('native-input-fx-preset-move-up'),md=document.getElementById('native-input-fx-preset-move-down');return {value:s.value,options:[...s.options].map(o=>[o.value,o.textContent]),disabled:s.disabled,deleteDisabled:d.disabled,renameDisabled:r.disabled,renameFocused:document.activeElement===r,duplicateDisabled:u.disabled,duplicateFocused:document.activeElement===u,moveUpDisabled:mu.disabled,moveUpFocused:document.activeElement===mu,moveDownDisabled:md.disabled,moveDownFocused:document.activeElement===md,focused:document.activeElement===s,name:document.getElementById('native-input-fx-preset-name').value,status:document.getElementById('native-status').textContent};})()`);
   const nativePresetState=()=>evaluate(`(async()=>{const snap=await AionNative.request({operation:'snapshot'}),full=await AionNative.request({operation:'mixer',action:'presets'});const slots=list=>(list||[]).map(fx=>({slot:fx.slot,backend:fx.backend,enabled:fx.enabled,freq:fx.parameters?.p1Freq,gain:fx.parameters?.p1Gain}));return {generation:snap.generation,presets:(snap.mixer?.presets||[]).map(p=>({id:Number(p.id),name:String(p.name)})),stored:(full.presets||[]).map(p=>({id:Number(p.id),name:String(p.name),slots:slots(p.fxSlots)})),slots:slots(snap.mixer?.inputs?.[0]?.fxSlots)};})()`);
   const waitFxUi=async(predicate,label)=>{let dom,native;for(let n=0;n<160;++n){dom=await presetState();native=await nativePresetState();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native}));};
   const setInputFx=async(parameters,slot=0,enabled=true)=>{
    const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,backend:'native:eq',enabled:${enabled},parameters:${JSON.stringify(parameters)}});})()`);
    assert(reply.ok,'input FX chain fixture accepted: '+JSON.stringify(reply));
   };
   const clearInputFx=async slot=>{
    const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,backend:'empty'});})()`);
    assert(reply.ok,'input FX slot '+slot+' cleared for fixture');
   };
   const savePresetViaUi=async name=>{
    await evaluate(`(()=>{const n=document.getElementById('native-input-fx-preset-name');n.focus();n.value=${JSON.stringify(name)};n.dispatchEvent(new Event('input',{bubbles:true}));document.getElementById('native-input-fx-preset-save').click();})()`);
    const result=await waitFxUi((dom,native)=>{const entry=native.presets.find(p=>p.name===name);return dom.name===''&&entry&&dom.options.some(o=>o[1]===name)&&dom.value===String(entry.id)&&!dom.deleteDisabled;},'save preset '+name);
    const entry=result.native.presets.find(p=>p.name===name);createdIds.push(entry.id);
    return result;
   };
   const focusAndChrome=async value=>{
    const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-preset');s.focus();s.value=${JSON.stringify(value)};s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(focused,'preset select keeps focus while changing selection');
   };
   const renameViaUi=async name=>{
    await evaluate(`(()=>{const n=document.getElementById('native-input-fx-preset-name');n.focus();n.value=${JSON.stringify(name)};n.dispatchEvent(new Event('input',{bubbles:true}));const b=document.getElementById('native-input-fx-preset-rename');b.focus();b.click();})()`);
   };
   const duplicateViaUi=async name=>{
    await evaluate(`(()=>{const n=document.getElementById('native-input-fx-preset-name');n.focus();n.value=${JSON.stringify(name)};n.dispatchEvent(new Event('input',{bubbles:true}));const b=document.getElementById('native-input-fx-preset-duplicate');b.focus();b.click();})()`);
   };
   const moveViaUi=async direction=>{
    await evaluate(`(()=>{const b=document.getElementById('native-input-fx-preset-move-${direction}');if(!b)throw Error('missing move control');b.focus();b.click();})()`);
   };
   const relativeOrder=(ids,values)=>values.filter(id=>ids.includes(id)).join(',');
   let createdIds=[];
   try{
    for(let slot=0;slot<4;++slot)await clearInputFx(slot);
    const controls=await evaluate(`(()=>{const e=id=>document.getElementById(id);return ['native-input-fx-preset','native-input-fx-preset-name','native-input-fx-preset-save'].every(id=>e(id)&&!e(id).disabled)&&!!e('native-input-fx-preset-rename')&&!!e('native-input-fx-preset-duplicate')&&!!e('native-input-fx-preset-move-up')&&!!e('native-input-fx-preset-move-down')&&!!e('native-input-fx-preset-delete');})()`);
    assert(controls,'input FX preset controls are enabled with audio');
    assert((await presetState()).renameDisabled,'rename disabled without a selected preset');
    assert((await presetState()).duplicateDisabled,'duplicate disabled without a selected preset');
    assert((await presetState()).moveUpDisabled&&(await presetState()).moveDownDisabled,'move controls disabled without a selected preset');
    await setInputFx({p1Freq:1200,p1Gain:9});
    let saved=await savePresetViaUi(presetLead);
    const lead=saved.native.presets.find(p=>p.name===presetLead);
    assert(saved.dom.options.some(o=>o[0]===String(lead.id))&&saved.dom.value===String(lead.id)&&!saved.dom.deleteDisabled,'first UI save selects the new preset and enables delete');
    await setInputFx({p1Freq:3000,p1Gain:-4});
    await setInputFx({p1Freq:800,p1Gain:-3},2,false);
    saved=await savePresetViaUi(presetBass);
    const bass=saved.native.presets.find(p=>p.name===presetBass);
    assert(saved.dom.options.some(o=>o[0]===String(lead.id))&&saved.dom.options.some(o=>o[0]===String(bass.id))&&saved.dom.value===String(bass.id)&&!saved.dom.deleteDisabled,'second UI save selects its stable ID');
    // Focused MOVE UP/MOVE DOWN use the selected visible preset. A rejected
    // native move surfaces its error without changing order/focus/selection or
    // the chain; retrying clears stale status and swaps only library order.
    const beforeMovePresets=await nativePresetState();
    assert(!saved.dom.moveUpDisabled&&saved.dom.moveDownDisabled,'last selected preset enables move up and disables move down');
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.fxMoveReject={count:0,restore(){b.emitEvent=original;delete window.fxMoveReject;}};b.emitEvent=function(name,message){const request=message?.params?.[0];if(name==='__juce__invoke'&&request?.operation==='mixer'&&request.action==='movePreset'&&window.fxMoveReject.count++===0){message={...message,params:[{...request,presetId:999999999}]};}return original.call(this,name,message);};})()`);
    try{
     await moveViaUi('up');
     const rejectedMove=await waitFxUi((dom,native)=>dom.value===String(bass.id)&&dom.moveUpFocused&&!dom.moveUpDisabled&&dom.moveDownDisabled&&dom.status.includes('Unknown input FX preset')&&relativeOrder([lead.id,bass.id],native.presets.map(p=>p.id))===`${lead.id},${bass.id}`,'rejected move surfaces error and keeps order/selection/focus');
     assert.deepEqual(rejectedMove.native.stored,beforeMovePresets.stored,'rejected move leaves stored presets and chains untouched');
     assert.deepEqual(rejectedMove.native.slots,beforeMovePresets.slots,'rejected move leaves the current FX chain untouched');
    }finally{
     await evaluate(`window.fxMoveReject?.restore()`);
    }
    await moveViaUi('up');
    const movedUp=await waitFxUi((dom,native)=>{
     const ids=[lead.id,bass.id],order=`${bass.id},${lead.id}`;
     return dom.value===String(bass.id)&&dom.moveUpDisabled&&!dom.moveDownDisabled&&relativeOrder(ids,native.presets.map(p=>p.id))===order&&relativeOrder(ids,native.stored.map(p=>p.id))===order&&relativeOrder(ids,dom.options.map(o=>Number(o[0])))===order&&!dom.status.includes('Unknown input FX preset');
    },'move up swaps selected preset order and clears rejection status');
    assert.deepEqual(movedUp.native.stored.find(p=>p.id===lead.id),beforeMovePresets.stored.find(p=>p.id===lead.id),'move up preserves the other preset');
    assert.deepEqual(movedUp.native.stored.find(p=>p.id===bass.id),beforeMovePresets.stored.find(p=>p.id===bass.id),'move up preserves the selected preset chain');
    assert.deepEqual(movedUp.native.slots,beforeMovePresets.slots,'move up leaves the current FX chain untouched');
    await moveViaUi('down');
    const movedBack=await waitFxUi((dom,native)=>{
     const ids=[lead.id,bass.id],order=`${lead.id},${bass.id}`;
     return dom.value===String(bass.id)&&!dom.moveUpDisabled&&dom.moveDownDisabled&&relativeOrder(ids,native.presets.map(p=>p.id))===order&&relativeOrder(ids,native.stored.map(p=>p.id))===order&&relativeOrder(ids,dom.options.map(o=>Number(o[0])))===order;
    },'move down restores selected preset order');
    assert.deepEqual(movedBack.native.stored.find(p=>p.id===lead.id),beforeMovePresets.stored.find(p=>p.id===lead.id),'move down preserves the other preset');
    assert.deepEqual(movedBack.native.stored.find(p=>p.id===bass.id),beforeMovePresets.stored.find(p=>p.id===bass.id),'move down preserves the selected preset chain');
    assert.deepEqual(movedBack.native.slots,beforeMovePresets.slots,'move down leaves the current FX chain untouched');
    // Focused apply back to Lead.
    await focusAndChrome(String(lead.id));
    const appliedLead=await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.focused&&!dom.deleteDisabled&&!dom.renameDisabled&&native.slots.length===1&&native.slots[0].gain===9&&native.slots[0].freq===1200,'focused Lead apply');
    assert.deepEqual(appliedLead.native.stored.find(p=>p.id===lead.id).slots,appliedLead.native.slots,'native preset apply matches the stored chain');
    // Focused rename control: duplicate and malformed names are rejected
    // atomically without changing presets, FX chain, selection or focus; a
    // valid retry updates the UTF-8 label, clears rejection status and keeps
    // the stable ID, delete/rename state and focus coherent.
    const beforeRename=await nativePresetState();
    await renameViaUi(presetBass);
    const duplicateRejected=await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.renameFocused&&!dom.renameDisabled&&!dom.deleteDisabled&&dom.name===presetBass&&dom.status.includes('already exists')&&native.presets.find(p=>p.id===lead.id)?.name===presetLead&&native.presets.find(p=>p.id===bass.id)?.name===presetBass,'duplicate rename rejected atomically');
    assert.deepEqual(duplicateRejected.native.stored,beforeRename.stored,'duplicate rename leaves all stored presets and chains untouched');
    assert.deepEqual(duplicateRejected.native.slots,beforeRename.slots,'duplicate rename leaves the current FX chain untouched');
    await renameViaUi('   ');
    await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.renameFocused&&!dom.renameDisabled&&!dom.deleteDisabled&&dom.status.includes('Enter an input FX preset name')&&native.presets.find(p=>p.id===lead.id)?.name===presetLead,'blank rename rejected without a request');
    await renameViaUi('x'.repeat(65));
    const invalidRejected=await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.renameFocused&&!dom.renameDisabled&&!dom.deleteDisabled&&dom.name==='x'.repeat(65)&&dom.status.includes('Invalid input FX preset name')&&native.presets.find(p=>p.id===lead.id)?.name===presetLead,'overlong rename rejected by native owner');
    assert.deepEqual(invalidRejected.native.stored,beforeRename.stored,'invalid rename leaves all stored presets and chains untouched');
    assert.deepEqual(invalidRejected.native.slots,beforeRename.slots,'invalid rename leaves the current FX chain untouched');
    await renameViaUi(presetLeadRenamed);
    const renamed=await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.renameFocused&&!dom.renameDisabled&&!dom.deleteDisabled&&dom.name===''&&dom.options.some(o=>o[0]===String(lead.id)&&o[1]===presetLeadRenamed)&&native.presets.find(p=>p.id===lead.id)?.name===presetLeadRenamed&&native.stored.find(p=>p.id===lead.id)?.name===presetLeadRenamed&&native.presets.find(p=>p.id===bass.id)?.name===presetBass&&!dom.status.includes('Invalid input FX preset name')&&!dom.status.includes('already exists'),'rename retry updates UTF-8 label and clears rejection status');
    assert.deepEqual(renamed.native.stored.find(p=>p.id===lead.id).slots,beforeRename.stored.find(p=>p.id===lead.id).slots,'rename keeps the stored preset FX chain');
    assert.deepEqual(renamed.native.stored.find(p=>p.id===bass.id).slots,beforeRename.stored.find(p=>p.id===bass.id).slots,'rename keeps other preset chains');
    assert.deepEqual(renamed.native.slots,beforeRename.slots,'rename leaves the current FX chain untouched');
    // Focused duplicate control: blank and duplicate names reject atomically;
    // a valid retry copies the source chain to a fresh monotonic ID, clears
    // rejection status, selects the new preset and keeps duplicate focus.
    const beforeDuplicatePresets=await nativePresetState();
    const presetLeadCopy=prefix+'Lead Copy Ñ Ü';
    await duplicateViaUi('   ');
    await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.duplicateFocused&&!dom.duplicateDisabled&&!dom.deleteDisabled&&dom.status.includes('Enter an input FX preset name')&&native.presets.find(p=>p.id===lead.id)?.name===presetLeadRenamed,'blank duplicate rejected without a request');
    await duplicateViaUi(presetBass);
    const duplicatePresetRejected=await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.duplicateFocused&&!dom.duplicateDisabled&&!dom.deleteDisabled&&dom.name===presetBass&&dom.status.includes('already exists')&&native.presets.find(p=>p.id===lead.id)?.name===presetLeadRenamed,'duplicate preset with existing name rejected atomically');
    assert.deepEqual(duplicatePresetRejected.native.stored,beforeDuplicatePresets.stored,'rejected preset duplicate leaves all stored presets and chains untouched');
    assert.deepEqual(duplicatePresetRejected.native.slots,beforeDuplicatePresets.slots,'rejected preset duplicate leaves the current FX chain untouched');
    const duplicateSourceStored=beforeDuplicatePresets.stored.find(p=>p.id===lead.id);
    await duplicateViaUi(presetLeadCopy);
    const duplicated=await waitFxUi((dom,native)=>{
     const copy=native.presets.find(p=>p.name===presetLeadCopy);
     return copy&&dom.options.some(o=>o[0]===String(copy.id)&&o[1]===presetLeadCopy)&&dom.value===String(copy.id)&&dom.duplicateFocused&&!dom.duplicateDisabled&&!dom.deleteDisabled&&!dom.renameDisabled&&dom.name===''&&!dom.status.includes('already exists')&&!dom.status.includes('Invalid input FX preset name')&&native.stored.find(p=>p.id===copy.id)?.name===presetLeadCopy;
    },'duplicate preset retry allocates a new selected ID and clears rejection status');
    const copyEntry=duplicated.native.presets.find(p=>p.name===presetLeadCopy),copyStored=duplicated.native.stored.find(p=>p.id===copyEntry.id);
    createdIds.push(copyEntry.id);
    assert(copyEntry.id>Math.max(lead.id,bass.id),'duplicated preset allocates a fresh monotonic ID');
    assert.deepEqual(copyStored.slots,duplicateSourceStored.slots,'duplicated preset copies the source FX chain');
    assert.deepEqual(duplicated.native.stored.find(p=>p.id===lead.id),duplicateSourceStored,'duplicate leaves the source preset unchanged');
    assert.deepEqual(duplicated.native.stored.find(p=>p.id===bass.id),beforeDuplicatePresets.stored.find(p=>p.id===bass.id),'duplicate leaves other presets unchanged');
    assert.deepEqual(duplicated.native.slots,beforeDuplicatePresets.slots,'duplicate leaves the current FX chain untouched');
    // Move the selected copy up one slot (last -> middle) so MOVE UP remains
    // enabled: focus stays on the control and the reordered library is saved.
    const beforeCopyMove=await nativePresetState();
    await moveViaUi('up');
    const reordered=await waitFxUi((dom,native)=>{
     const ids=[lead.id,bass.id,copyEntry.id],order=`${lead.id},${copyEntry.id},${bass.id}`;
     return dom.value===String(copyEntry.id)&&dom.moveUpFocused&&!dom.moveUpDisabled&&!dom.moveDownDisabled&&relativeOrder(ids,native.presets.map(p=>p.id))===order&&relativeOrder(ids,native.stored.map(p=>p.id))===order&&relativeOrder(ids,dom.options.map(o=>Number(o[0])))===order;
    },'move up reorders selected copy while keeping focus');
    assert.deepEqual(reordered.native.stored.find(p=>p.id===lead.id),beforeCopyMove.stored.find(p=>p.id===lead.id),'copy move preserves Lead preset');
    assert.deepEqual(reordered.native.stored.find(p=>p.id===bass.id),beforeCopyMove.stored.find(p=>p.id===bass.id),'copy move preserves Bass preset');
    assert.deepEqual(reordered.native.stored.find(p=>p.id===copyEntry.id),beforeCopyMove.stored.find(p=>p.id===copyEntry.id),'copy move preserves copied preset');
    assert.deepEqual(reordered.native.slots,beforeCopyMove.slots,'copy move leaves the current FX chain untouched');
    if(snapshot.audioReady){
     const saveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'save',path:${JSON.stringify(presetProjectFile)},overwrite:true,generation:s.generation,expiresAt:Date.now()+4000});})()`);
     assert(saveReply.ok&&saveReply.queued,'WebView2 project save admitted: '+JSON.stringify(saveReply));
     let savedSnap;
     for(let n=0;n<300;++n){savedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy)break;await delay(100);}
     assert(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy,'WebView2 project save completed: '+JSON.stringify({state:savedSnap.projectSaveState,status:savedSnap.projectSaveStatus}));
     await focusAndChrome(String(lead.id));
     await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.focused&&native.presets.find(p=>p.id===lead.id)?.name===presetLeadRenamed,'select renamed Lead before temporary reopen rename');
     await renameViaUi(prefix+'Temporary open name');
     await waitFxUi((dom,native)=>dom.options.some(o=>o[0]===String(lead.id)&&o[1]===prefix+'Temporary open name'),'temporary rename before reopen');
     const openReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'open',path:${JSON.stringify(presetProjectFile)},replace:false,generation:s.generation});})()`);
     assert(openReply.ok&&openReply.queued,'WebView2 project open admitted: '+JSON.stringify(openReply));
     let openedSnap;
     for(let n=0;n<400;++n){openedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady&&(openedSnap.mixer?.inputs?.[0]?.fxSlots||[]).length===1&&openedSnap.mixer.inputs[0].fxSlots[0]?.parameters?.p1Gain===9)break;await delay(100);}
     assert(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady,'WebView2 project open completed: '+JSON.stringify({state:openedSnap.projectOpenState,status:openedSnap.projectOpenStatus}));
     const reopened=await waitFxUi((dom,native)=>{
      const ids=[lead.id,bass.id,copyEntry.id],order=`${lead.id},${copyEntry.id},${bass.id}`;
      return native.presets.find(p=>p.id===lead.id)?.name===presetLeadRenamed&&native.stored.find(p=>p.id===lead.id)?.name===presetLeadRenamed&&dom.options.some(o=>o[0]===String(lead.id)&&o[1]===presetLeadRenamed)&&native.presets.find(p=>p.id===bass.id)?.name===presetBass&&native.presets.find(p=>p.id===copyEntry.id)?.name===presetLeadCopy&&native.stored.find(p=>p.id===copyEntry.id)?.name===presetLeadCopy&&dom.options.some(o=>o[0]===String(copyEntry.id)&&o[1]===presetLeadCopy)&&relativeOrder(ids,native.presets.map(p=>p.id))===order&&relativeOrder(ids,native.stored.map(p=>p.id))===order&&relativeOrder(ids,dom.options.map(o=>Number(o[0])))===order;
     },'WebView2 save/open restores renamed, duplicated and reordered presets, UTF-8 names, stable IDs and order');
     assert.deepEqual(reopened.native.stored.find(p=>p.id===lead.id).slots,beforeRename.stored.find(p=>p.id===lead.id).slots,'reopened preset keeps its FX chain');
     assert.deepEqual(reopened.native.stored.find(p=>p.id===copyEntry.id).slots,duplicateSourceStored.slots,'reopened duplicated preset keeps its copied FX chain');
     const afterOpenName=prefix+'AfterOpen';
     const afterOpen=await savePresetViaUi(afterOpenName);
     const afterOpenId=afterOpen.native.presets.find(p=>p.name===afterOpenName).id;
     assert(afterOpenId>Math.max(...reopened.native.presets.map(p=>p.id)),'reopened project continues monotonic preset IDs');
     await focusAndChrome(String(lead.id));
     await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.focused&&!dom.deleteDisabled&&!dom.renameDisabled&&native.slots.length===1&&native.slots[0].gain===9,'focused Lead selection restored after reopen');
    }
    // Real native rejection: rewrite only the next applyPreset through the
    // production bridge to an unknown ID, so the native owner returns ok:false.
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.fxPresetReject={count:0,restore(){b.emitEvent=original;delete window.fxPresetReject;}};b.emitEvent=function(name,message){const request=message?.params?.[0];if(name==='__juce__invoke'&&request?.operation==='mixer'&&request.action==='applyPreset'&&window.fxPresetReject.count++===0){message={...message,params:[{...request,presetId:999999999}]};}return original.call(this,name,message);};})()`);
    try{
     await focusAndChrome(String(bass.id));
     const rejected=await waitFxUi((dom,native)=>dom.value===String(lead.id)&&dom.focused&&!dom.deleteDisabled&&native.slots.length===1&&native.slots[0].gain===9&&dom.status.includes('Unknown input FX preset'),'rejected apply restores the previous focused selection');
     assert.equal(rejected.native.slots[0].freq,1200,'rejected apply leaves the native FX chain untouched');
    }finally{
     await evaluate(`window.fxPresetReject?.restore()`);
    }
    // Same-option retry after the rejection.
    await focusAndChrome(String(bass.id));
    await waitFxUi((dom,native)=>dom.value===String(bass.id)&&dom.focused&&!dom.deleteDisabled&&native.slots.length===2&&native.slots[0].gain===-4&&native.slots[1].slot===2&&native.slots[1].gain===-3&&!dom.status.includes('Unknown input FX preset'),'same-option retry applies and clears the rejection status');
    // Focused library rebuild/removal: external deletion of the unselected
    // option preserves the focused selection; deleting the selected option
    // clears the display and delete state while focus remains on the select.
    const deleteUnselected=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${lead.id},generation:s.generation});})()`);
    assert(deleteUnselected.ok,'external delete of Lead accepted');
    await waitFxUi((dom,native)=>dom.options.every(o=>o[0]!==String(lead.id))&&dom.options.some(o=>o[0]===String(bass.id))&&dom.value===String(bass.id)&&dom.focused&&!dom.deleteDisabled,'focused library rebuild keeps the selected option');
    const deleteSelected=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${bass.id},generation:s.generation});})()`);
    assert(deleteSelected.ok,'external delete of selected Bass accepted');
    await waitFxUi((dom,native)=>dom.options.every(o=>o[0]!==String(bass.id))&&dom.value===''&&dom.focused&&dom.deleteDisabled,'focused library removal clears selection and delete');
    createdIds=[];
    // Save/delete state through the actual UI controls.
    await setInputFx({p1Freq:1800,p1Gain:5});
    saved=await savePresetViaUi(presetDelete);
    const deleting=saved.native.presets.find(p=>p.name===presetDelete);
    assert(saved.dom.value===String(deleting.id)&&!saved.dom.deleteDisabled,'save/delete fixture preset is selected');
    const beforeDeleteSlots=saved.native.slots;
    await evaluate(`(()=>{const s=document.getElementById('native-input-fx-preset');s.focus();document.getElementById('native-input-fx-preset-delete').click();})()`);
    await waitFxUi((dom,native)=>native.presets.every(p=>p.id!==deleting.id)&&dom.options.every(o=>o[0]!==String(deleting.id))&&dom.value===''&&dom.deleteDisabled&&dom.focused,'focused delete clears the preset state');
    assert.deepEqual((await nativePresetState()).slots,beforeDeleteSlots,'deletePreset leaves the current FX chain untouched');
    createdIds=[];
    console.log('PASS: actual WebView2 focused input FX preset select/rename/duplicate, rejection retry, save/open reopen with UTF-8 stable IDs and copied chain, native rejection restore, same-option retry, save/delete state and focused library rebuild/removal');
   }finally{
    try{fs.rmSync(presetProjectFile,{force:true});}catch{}
    try{
     const remaining=await nativePresetState();
     for(const preset of remaining.presets){
      if(!preset.name.startsWith(prefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${preset.id},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=originalSlots.find(fx=>fx.slot===slot);
      const restore=original?{backend:original.backend,enabled:original.enabled,parameters:original.parameters}:{backend:'empty'};
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    try{await evaluate(`(()=>{const n=document.getElementById('native-input-fx-preset-name');if(n)n.value='';})()`);}catch{}
   }
  }
  // Actual InputId 0 native Compressor controls through the real WebView2 DOM:
  // appear only in the input tab, target the selected slot with exact
  // generation-bound requests, preserve other slots/inputs/Loop track compressor
  // settings and project reload state.
  {
   const compDefaults={threshold:-16,ratio:4,knee:10,attack:.01,release:.15,gain:2,mix:1};
   const compNames=['threshold','ratio','knee','attack','release','gain','mix'];
   const compPresets=['default','modern','drums','guitar','vocals','soft','hard','sustain','parallel-crush','gentle-glide','snap'];
   const originalSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalSlots=originalSnap.mixer?.inputs?.[0]?.fxSlots||[];
   const originalInput=(({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(originalSnap.mixer?.inputs?.[0]||{});
   const originalTrackComp=JSON.stringify(originalSnap.tracks?.[0]?.compressor??null);
   const compPrefix='UI COMP '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   const compProjectFile=path.join(output,'native-ui-smoke-compressor-'+Date.now().toString(36)+'.aionp');
   const compNormalize=list=>(list||[]).filter(fx=>fx.backend&&fx.backend!=='empty').map(fx=>fx.backend==='native:compressor'
    ?{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:Object.fromEntries(compNames.map(name=>[name,fx.parameters?.[name]]))}
    :{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,parameters:fx.parameters}).sort((a,b)=>a.slot-b.slot);
   const compSnap=async()=>{const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);return {snap,slots:compNormalize(snap.mixer?.inputs?.[0]?.fxSlots)};};
   const compUi=()=>evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot'),names=${JSON.stringify(compNames)},panel=document.getElementById('native-input-fx-panel'),input=document.getElementById('inputTracksContainer');const ui={slot:s.value,focused:document.activeElement===s,enabled:el('native-input-compressor-enabled').checked,preset:el('native-input-compressor-preset').value,presetFocused:document.activeElement?.id==='native-input-compressor-preset',active:document.activeElement?.id||'',inPanel:['native-input-compressor-enabled','native-input-compressor-preset',...names.flatMap(name=>['native-input-compressor-'+name,'native-input-compressor-'+name+'-value'])].every(id=>{const e=el(id);return !!e&&panel.contains(e)&&!input.querySelector('#'+id);}),values:{},texts:{}};for(const name of names){ui.values[name]=Number(el('native-input-compressor-'+name).value);ui.texts[name]=el('native-input-compressor-'+name+'-value').textContent;}return ui;})()`);
   const compRequest=async(slot,fields)=>{const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(fields)}});})()`);assert(reply.ok,'compressor fixture accepted: '+JSON.stringify(reply));};
   const compWaitUi=async(predicate,label)=>{let dom,native;for(let n=0;n<180;++n){dom=await compUi();native=await compSnap();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native:native.slots}));};
   const compFocusSlot=async slot=>{
    const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.focus();s.value='${slot}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(focused,'compressor slot selector keeps focus while choosing placement '+slot);
   };
   const compPresetExpected=(()=>{const base={threshold:-24,ratio:6,knee:5,attack:.015,release:.1,gain:4,mix:1};const makeup=Math.min(25,(1-1/6)*24-1);base.gain=Math.pow(10,makeup/20);return base;})();
   const compSteps={threshold:1,ratio:.1,knee:1,attack:.001,release:.01,gain:.1,mix:.01};
   const compNear=(actual,expected,tolerance=1e-4)=>Math.abs(actual-expected)<=tolerance;
   const compOnStep=(name,dom,native)=>Math.abs(dom-native)<=compSteps[name]/2+1e-6;
   let compPresetId=null,compRequestsInstalled=false;
   try{
    for(let slot=0;slot<4;++slot)await compRequest(slot,{backend:'empty'});
    await compRequest(1,{backend:'native:eq',enabled:true,parameters:{p1Freq:1200,p1Gain:3}});
    await compRequest(3,{backend:'native:compressor',enabled:true,preset:'hard'});
    // Track Compressor fixture must remain independent from all InputId 0 edits.
    const trackCompReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'compressor',track:0,action:'set',values:{threshold:-22,ratio:6,gain:3.5},generation:s.generation,expiresAt:Date.now()+3000});})()`);
    assert(trackCompReply.ok,'track Compressor fixture accepted');
    let trackCompSet;
    for(let n=0;n<80;++n){trackCompSet=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(trackCompSet.tracks[0].compressor.values.threshold+22)<1e-6&&Math.abs(trackCompSet.tracks[0].compressor.values.ratio-6)<1e-6&&Math.abs(trackCompSet.tracks[0].compressor.values.gain-3.5)<1e-6)break;await delay(50);}
    assert(Math.abs(trackCompSet.tracks[0].compressor.values.threshold+22)<1e-6&&Math.abs(trackCompSet.tracks[0].compressor.values.ratio-6)<1e-6&&Math.abs(trackCompSet.tracks[0].compressor.values.gain-3.5)<1e-6,'track Compressor fixture committed');
    const trackCompFixture=JSON.stringify(trackCompSet.tracks[0].compressor);
    const originalFixtureSlots=await compSnap();
    await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
    assert(await evaluate(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0`),'input tab selected for Compressor fixture');
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.compFxRequests={calls:[],restore(){b.emitEvent=original;delete window.compFxRequests;}};b.emitEvent=function(name,message){if(name==='__juce__invoke'){const request=message?.params?.[0];if(request?.operation==='mixer'&&request.action==='fx'){const {_aionSession,...clean}=request;window.compFxRequests.calls.push(clean);}}return original.call(this,name,message);};})()`);
    compRequestsInstalled=true;
    await compFocusSlot(0);
    const emptyUi=await compWaitUi((dom,native)=>dom.slot==='0'&&dom.focused&&!dom.enabled&&dom.preset===''&&compNames.every(name=>dom.values[name]===compDefaults[name])&&dom.texts.attack==='0.010'&&dom.texts.gain==='2.00'&&dom.inPanel,'empty slot 0 shows Compressor defaults/bypass in input panel');
    assert.deepEqual(emptyUi.native.slots,originalFixtureSlots.slots,'empty Compressor fixture state reads baseline');
    assert.equal(await evaluate(`window.compFxRequests.calls.length`),0,'selecting empty Compressor slot sends no request');
    // Parameter edit on empty slot creates only slot 0 with exact changed field.
    const beforeCreate=await compSnap();
    await evaluate(`(()=>{window.compFxRequests.calls.length=0;const c=document.getElementById('native-input-compressor-threshold');c.focus();c.value='-24';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const created=await compWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-compressor-threshold'&&dom.values.threshold===-24&&dom.texts.threshold==='-24.00'
      &&changed?.backend==='native:compressor'&&changed.enabled===false&&changed.preset===''&&changed.parameters.threshold===-24
      &&compNames.every(name=>compNear(changed.parameters[name],name==='threshold'?-24:compDefaults[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(name==='attack'?3:2))
      &&JSON.stringify(others)===JSON.stringify(beforeCreate.slots.filter(fx=>fx.slot!==0));
    },'empty selected slot Compressor parameter edit creates only that slot');
    await evaluate(`window.compFxRequests.calls.length===1||(()=>{throw Error('expected one compressor parameter request, got '+window.compFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.compFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeCreate.snap.generation,backend:'native:compressor',parameters:{threshold:-24}},'empty slot Compressor parameter sends exact generation-bound changed-field request');
    // Enable checkbox targets only the selected slot.
    const beforeEnable=await compSnap();
    await evaluate(`(()=>{window.compFxRequests.calls.length=0;const e=document.getElementById('native-input-compressor-enabled');e.focus();e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const enabled=await compWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-compressor-enabled'&&dom.enabled&&changed?.enabled===true&&changed.preset===''&&changed.parameters.threshold===-24
      &&JSON.stringify(others)===JSON.stringify(beforeEnable.slots.filter(fx=>fx.slot!==0));
    },'selected Compressor enable changes only slot 0');
    await evaluate(`window.compFxRequests.calls.length===1||(()=>{throw Error('expected one compressor enable request, got '+window.compFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.compFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeEnable.snap.generation,backend:'native:compressor',enabled:true},'Compressor enable sends exact generation-bound request');
    // Preset selection applies native frozen values and keeps focus.
    const beforePreset=await compSnap();
    await evaluate(`(()=>{window.compFxRequests.calls.length=0;const p=document.getElementById('native-input-compressor-preset');p.focus();p.value='drums';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const presetApplied=await compWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.preset==='drums'&&dom.presetFocused&&dom.enabled&&changed?.enabled===true&&changed.preset==='drums'
      &&compNames.every(name=>compNear(changed.parameters[name],compPresetExpected[name])&&compOnStep(name,dom.values[name],changed.parameters[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(name==='attack'?3:2))
      &&JSON.stringify(others)===JSON.stringify(beforePreset.slots.filter(fx=>fx.slot!==0));
    },'Compressor preset drums applies frozen native values with focus');
    await evaluate(`window.compFxRequests.calls.length===1||(()=>{throw Error('expected one compressor preset request, got '+window.compFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.compFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforePreset.snap.generation,backend:'native:compressor',preset:'drums'},'Compressor preset sends exact generation-bound request');
    // Manual parameter edit resets preset to custom and preserves other compressor values.
    const beforeGain=await compSnap();
    await evaluate(`(()=>{window.compFxRequests.calls.length=0;const c=document.getElementById('native-input-compressor-gain');c.focus();c.value='3.5';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const gainEdited=await compWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-compressor-gain'&&dom.preset===''&&dom.values.gain===3.5&&dom.texts.gain==='3.50'
      &&changed?.enabled===true&&changed.preset===''&&changed.parameters.gain===3.5&&compNear(changed.parameters.threshold,compPresetExpected.threshold)
      &&JSON.stringify(others)===JSON.stringify(beforeGain.slots.filter(fx=>fx.slot!==0));
    },'Compressor manual gain edit resets preset and preserves focus');
    await evaluate(`window.compFxRequests.calls.length===1||(()=>{throw Error('expected one compressor parameter request, got '+window.compFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.compFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeGain.snap.generation,backend:'native:compressor',parameters:{gain:3.5}},'Compressor parameter sends exact generation-bound changed-field request');
    // Save FX-only library preset containing Compressor chain, mutate slot, apply restores it.
    const saveComp=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'savePreset',inputId:0,name:${JSON.stringify(compPrefix+'Chain')},generation:s.generation});})()`);
    assert(saveComp.ok&&saveComp.preset?.id,'Compressor chain preset saved');
    compPresetId=Number(saveComp.preset.id);
    await compRequest(0,{backend:'native:eq',enabled:false});
    await compRequest(1,{backend:'empty'});
    const mutated=await compWaitUi(dom=>dom.slot==='0'&&!dom.enabled&&dom.preset===''&&dom.values.threshold===-16,'Compressor chain cleared before preset apply');
    assert(mutated.native.slots.length===2&&mutated.native.slots.some(fx=>fx.slot===0&&fx.backend==='native:eq')&&mutated.native.slots.some(fx=>fx.slot===3&&fx.backend==='native:compressor'),'preset apply fixture keeps EQ slot and unrelated slot 3');
    const applyUi=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${compPresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(applyUi,'FX library preset selector keeps focus while applying Compressor chain');
    const restoredChain=await compWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&dom.values.gain===3.5&&dom.preset===''&&native.slots.length===3
     &&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:compressor'&&fx.enabled&&fx.parameters.gain===3.5&&compNear(fx.parameters.threshold,compPresetExpected.threshold))
     &&native.slots.some(fx=>fx.slot===1&&fx.backend==='native:eq'&&fx.parameters.p1Gain===3)
     &&native.slots.some(fx=>fx.slot===3&&fx.backend==='native:compressor'&&fx.enabled&&fx.preset==='hard'),'FX library apply restores Compressor and EQ chain');
    assert.equal(restoredChain.native.slots.find(fx=>fx.slot===0).preset,'','applied Compressor preset remains custom after manual parameter edit');
    // Slot switches are presentation-only and preserve state/other slots/inputs.
    await evaluate(`window.compFxRequests.calls.length=0`);
    await compFocusSlot(3);
    const slot3=await compWaitUi((dom,native)=>{
     const hard=native.slots.find(fx=>fx.slot===3);
     return dom.slot==='3'&&dom.focused&&dom.enabled&&dom.preset==='hard'
      &&hard?.preset==='hard'&&dom.values.threshold===-30&&dom.values.ratio===12&&dom.values.knee===0&&dom.values.mix===1
      &&compOnStep('attack',dom.values.attack,hard.parameters.attack)&&compOnStep('release',dom.values.release,hard.parameters.release)&&compOnStep('gain',dom.values.gain,hard.parameters.gain)
      &&JSON.stringify(native.slots)===JSON.stringify(restoredChain.native.slots);
    },'slot 3 shows its own native Compressor state');
    assert.equal(await evaluate(`window.compFxRequests.calls.length`),0,'switching to slot 3 sends no extra request');
    await compFocusSlot(1);
    const slot1=await compWaitUi((dom,native)=>dom.slot==='1'&&dom.focused&&!dom.enabled&&dom.preset===''&&compNames.every(name=>compNear(dom.values[name],compDefaults[name]))&&JSON.stringify(native.slots)===JSON.stringify(restoredChain.native.slots),'EQ slot 1 shows Compressor defaults without mutating state');
    assert.equal(await evaluate(`window.compFxRequests.calls.length`),0,'switching to EQ slot sends no Compressor request');
    await compFocusSlot(3);
    await compWaitUi(dom=>dom.slot==='3'&&dom.enabled&&dom.preset==='hard'&&dom.values.threshold===-30,'slot 3 restores its Compressor display');
    const afterSlotSwitch=await compSnap();
    assert.deepEqual(afterSlotSwitch.slots,restoredChain.native.slots,'slot switching preserves every input FX slot');
    assert.deepEqual((({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(afterSlotSwitch.snap.mixer.inputs[0]),originalInput,'input Compressor operations preserve InputId 0 router fields');
    assert.equal(JSON.stringify(afterSlotSwitch.snap.tracks[0].compressor),trackCompFixture,'input Compressor operations preserve Loop track Compressor settings');
    // Actual project save/open roundtrip restores Compressor slot state and UI.
    if(afterSlotSwitch.snap.audioReady){
     const saveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'save',path:${JSON.stringify(compProjectFile)},overwrite:true,generation:s.generation,expiresAt:Date.now()+4000});})()`);
     assert(saveReply.ok&&saveReply.queued,'Compressor project save admitted: '+JSON.stringify(saveReply));
     let savedSnap;
     for(let n=0;n<300;++n){savedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy)break;await delay(100);}
     assert(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy,'Compressor project save completed');
     const openReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'open',path:${JSON.stringify(compProjectFile)},replace:false,generation:s.generation});})()`);
     assert(openReply.ok&&openReply.queued,'Compressor project open admitted: '+JSON.stringify(openReply));
     let openedSnap;
     for(let n=0;n<400;++n){openedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady&&openedSnap.mixer?.inputs?.[0]?.fxSlots?.some(fx=>fx.slot===3&&fx.backend==='native:compressor'&&fx.preset==='hard'))break;await delay(100);}
     assert(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady,'Compressor project open completed');
     const reopenedSlots=compNormalize(openedSnap.mixer.inputs[0].fxSlots);
     assert.deepEqual(reopenedSlots,restoredChain.native.slots,'project save/open restores Compressor and EQ input FX slots');
     await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
     await compFocusSlot(3);
     await compWaitUi((dom,native)=>dom.slot==='3'&&dom.enabled&&dom.preset==='hard'&&dom.values.threshold===-30&&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:compressor'&&fx.enabled&&fx.parameters.gain===3.5),'reopened project UI displays restored Compressor slot');
     assert.equal(JSON.stringify((await compSnap()).snap.tracks[0].compressor),trackCompFixture,'project save/open preserves Loop track Compressor settings');
    }
    console.log('PASS: actual WebView2 InputId 0 Compressor controls appear only in the input tab, target the selected slot with exact generation-bound requests, preserve other slots/inputs/track Compressor settings and project reload state');
   }finally{
    try{await evaluate(`window.compFxRequests?.restore()`);}catch{}
    try{fs.rmSync(compProjectFile,{force:true});}catch{}
    try{
     const remaining=await evaluate(`AionNative.request({operation:'snapshot'})`);
     for(const preset of remaining.mixer?.presets||[]){
      if(!String(preset.name).startsWith(compPrefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${Number(preset.id)},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=originalSlots.find(fx=>fx.slot===slot);
      let restore={backend:'empty'};
      if(original){
       restore={backend:original.backend,enabled:original.enabled};
       if(original.backend==='native:eq'||original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')restore.parameters=original.parameters;
       if((original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')&&original.preset)restore.preset=original.preset;
      }
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    try{
     const restoredComp=JSON.parse(originalTrackComp);
     if(restoredComp){
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'compressor',track:0,action:'enable',enabled:${restoredComp.enabled},generation:s.generation,expiresAt:Date.now()+3000});})()`);
      if(restoredComp.preset)await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'compressor',track:0,action:'preset',preset:${JSON.stringify(restoredComp.preset)},generation:s.generation,expiresAt:Date.now()+3000});})()`);
      else await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'compressor',track:0,action:'set',values:${JSON.stringify(restoredComp.values)},generation:s.generation,expiresAt:Date.now()+3000});})()`);
     }
    }catch{}
    try{await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.value='3';s.dispatchEvent(new Event('change',{bubbles:true}));})()`);}catch{}
   }
  }
  // Actual InputId 0 native Delay controls through the real WebView2 DOM:
  // appear only in the input tab, target the selected slot with exact
  // generation-bound requests, preserve other slots/inputs/Loop track Delay
  // settings and project reload state.
  {
   const delayDefaults={time:.375,repetitions:4,damp:3000,mix:.4,panSpeed:0,panDepth:.8,sync:0};
   const delayNames=['time','repetitions','damp','mix','panSpeed','panDepth'];
   const delayAllNames=[...delayNames,'sync'];
   const delaySteps={time:.01,repetitions:1,damp:100,mix:.01,panSpeed:.1,panDepth:.1};
   const delaySlapback={time:.11,repetitions:1,damp:6000,mix:.30,panSpeed:0,panDepth:.8,sync:0};
   const originalSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalSlots=originalSnap.mixer?.inputs?.[0]?.fxSlots||[];
   const originalInput=(({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(originalSnap.mixer?.inputs?.[0]||{});
   const originalTrackDelay=JSON.stringify(originalSnap.tracks?.[0]?.delay??null);
   const originalSlotValue=await evaluate(`document.getElementById('native-input-fx-slot').value`);
   const delayPrefix='UI DLY '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   const delayProjectFile=path.join(output,'native-ui-smoke-delay-'+Date.now().toString(36)+'.aionp');
   const delayNormalize=list=>(list||[]).filter(fx=>fx.backend&&fx.backend!=='empty').map(fx=>fx.backend==='native:delay'
    ?{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:Object.fromEntries(delayAllNames.map(name=>[name,fx.parameters?.[name]]))}
    :{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,parameters:fx.parameters}).sort((a,b)=>a.slot-b.slot);
   const delaySnap=async()=>{const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);return {snap,slots:delayNormalize(snap.mixer?.inputs?.[0]?.fxSlots)};};
   const delayUi=()=>evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot'),names=${JSON.stringify(delayNames)},panel=document.getElementById('native-input-fx-panel'),input=document.getElementById('inputTracksContainer');const ui={slot:s.value,focused:document.activeElement===s,enabled:el('native-input-delay-enabled').checked,preset:el('native-input-delay-preset').value,presetFocused:document.activeElement?.id==='native-input-delay-preset',sync:el('native-input-delay-sync').checked,syncFocused:document.activeElement?.id==='native-input-delay-sync',active:document.activeElement?.id||'',inPanel:['native-input-delay-enabled','native-input-delay-preset','native-input-delay-sync',...names.flatMap(name=>['native-input-delay-'+name,'native-input-delay-'+name+'-value'])].every(id=>{const e=el(id);return !!e&&panel.contains(e)&&!input.querySelector('#'+id);}),values:{},texts:{}};for(const name of names){ui.values[name]=Number(el('native-input-delay-'+name).value);ui.texts[name]=el('native-input-delay-'+name+'-value').textContent;}return ui;})()`);
   const delayRequest=async(slot,fields)=>{const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(fields)}});})()`);assert(reply.ok,'delay fixture accepted: '+JSON.stringify(reply));};
   const delayWaitUi=async(predicate,label)=>{let dom,native;for(let n=0;n<180;++n){dom=await delayUi();native=await delaySnap();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native:native.slots}));};
   const delayFocusSlot=async slot=>{
    const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.focus();s.value='${slot}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(focused,'delay slot selector keeps focus while choosing placement '+slot);
   };
   const delayNear=(actual,expected,tolerance=1e-4)=>Math.abs(actual-expected)<=tolerance;
   const delayOnStep=(name,dom,native)=>Math.abs(dom-native)<=delaySteps[name]/2+1e-6;
   let delayPresetId=null;
   try{
    for(let slot=0;slot<4;++slot)await delayRequest(slot,{backend:'empty'});
    await delayRequest(1,{backend:'native:eq',enabled:true,parameters:{p1Freq:900,p1Gain:4}});
    await delayRequest(3,{backend:'native:delay',enabled:true,preset:'dub'});
    await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
    assert(await evaluate(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0`),'input tab selected for Delay fixture');
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.delayFxRequests={calls:[],restore(){b.emitEvent=original;delete window.delayFxRequests;}};b.emitEvent=function(name,message){if(name==='__juce__invoke'){const request=message?.params?.[0];if(request?.operation==='mixer'&&request.action==='fx'){const {_aionSession,...clean}=request;window.delayFxRequests.calls.push(clean);}}return original.call(this,name,message);};})()`);
    const baseline=await delaySnap();
    await delayFocusSlot(0);
    const emptyUi=await delayWaitUi((dom,native)=>dom.slot==='0'&&dom.focused&&!dom.enabled&&dom.preset===''&&!dom.sync
      &&delayNames.every(name=>delayOnStep(name,dom.values[name],delayDefaults[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&dom.inPanel,'empty slot 0 shows Delay defaults/bypass in input panel');
    assert.deepEqual(emptyUi.native.slots,baseline.slots,'empty Delay fixture state reads baseline');
    assert.equal(await evaluate(`window.delayFxRequests.calls.length`),0,'selecting empty Delay slot sends no request');
    // Preset selection applies frozen native values and keeps focus.
    const beforePreset=await delaySnap();
    await evaluate(`(()=>{window.delayFxRequests.calls.length=0;const p=document.getElementById('native-input-delay-preset');p.focus();p.value='slapback';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const presetApplied=await delayWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.preset==='slapback'&&dom.presetFocused&&!dom.enabled&&!dom.sync
      &&changed?.backend==='native:delay'&&changed.enabled===false&&changed.preset==='slapback'
      &&delayAllNames.every(name=>delayNear(changed.parameters[name],delaySlapback[name],name==='time'?1e-12:1e-9)&&(name==='sync'||delayOnStep(name,dom.values[name],changed.parameters[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2)))
      &&JSON.stringify(others)===JSON.stringify(beforePreset.slots.filter(fx=>fx.slot!==0));
    },'Delay preset slapback applies frozen native values with focus');
    await evaluate(`window.delayFxRequests.calls.length===1||(()=>{throw Error('expected one Delay preset request, got '+window.delayFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.delayFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforePreset.snap.generation,backend:'native:delay',preset:'slapback'},'Delay preset sends exact generation-bound request');
    // Manual parameter edit resets preset to custom and preserves other Delay values.
    const beforeTime=await delaySnap();
    await evaluate(`(()=>{window.delayFxRequests.calls.length=0;const c=document.getElementById('native-input-delay-time');c.focus();c.value='0.25';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const timeEdited=await delayWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-delay-time'&&dom.preset===''&&dom.values.time===.25&&dom.texts.time==='0.25'
      &&changed?.preset===''&&changed.parameters.time===.25&&delayNear(changed.parameters.mix,delaySlapback.mix,1e-9)
      &&JSON.stringify(others)===JSON.stringify(beforeTime.slots.filter(fx=>fx.slot!==0));
    },'Delay manual time edit resets preset and preserves focus');
    await evaluate(`window.delayFxRequests.calls.length===1||(()=>{throw Error('expected one Delay time request, got '+window.delayFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.delayFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeTime.snap.generation,backend:'native:delay',parameters:{time:.25}},'Delay time edit sends exact generation-bound changed-field request');
    // Sync checkbox and enable send exact changed fields for the selected slot.
    const beforeSync=await delaySnap();
    await evaluate(`(()=>{window.delayFxRequests.calls.length=0;const c=document.getElementById('native-input-delay-sync');c.focus();c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await delayWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0);
     return dom.slot==='0'&&dom.syncFocused&&dom.sync&&changed?.parameters.sync===1&&changed.preset==='';
    },'Delay sync edit stores native 1 parameter');
    assert.deepEqual(await evaluate(`window.delayFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeSync.snap.generation,backend:'native:delay',parameters:{sync:1}},'Delay sync sends exact generation-bound request');
    const beforeEnable=await delaySnap();
    await evaluate(`(()=>{window.delayFxRequests.calls.length=0;const c=document.getElementById('native-input-delay-enabled');c.focus();c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await delayWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0);
     return dom.slot==='0'&&dom.enabled&&dom.active==='native-input-delay-enabled'&&changed?.enabled===true&&changed.parameters.sync===1;
    },'Delay enable stores native enabled state and preserves focus');
    assert.deepEqual(await evaluate(`window.delayFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeEnable.snap.generation,backend:'native:delay',enabled:true},'Delay enable sends exact generation-bound request');
    // Save FX-only library preset containing Delay chain, mutate slot, apply restores it.
    const savedChain=(await delaySnap()).slots;
    const saveDelay=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'savePreset',inputId:0,name:${JSON.stringify(delayPrefix+'Chain')},generation:s.generation});})()`);
    assert(saveDelay.ok&&saveDelay.preset?.id,'Delay chain preset saved');
    delayPresetId=Number(saveDelay.preset.id);
    assert(saveDelay.preset.fxSlots.some(fx=>fx.backend==='native:delay'&&fx.slot===0&&fx.parameters.time===.25),'Delay library preset captures Delay slot parameters');
    await delayRequest(0,{backend:'empty'});
    const mutated=await delayWaitUi(dom=>dom.slot==='0'&&!dom.enabled&&dom.preset===''&&delayOnStep('time',dom.values.time,delayDefaults.time),'Delay slot cleared before preset apply');
    assert(!mutated.native.slots.some(fx=>fx.slot===0),'Delay chain cleared before preset apply');
    const applyUi=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${delayPresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(applyUi,'FX library preset selector keeps focus while applying Delay chain');
    const restoredChain=await delayWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&dom.values.time===.25&&dom.sync
      &&JSON.stringify(native.slots)===JSON.stringify(savedChain),'FX library apply restores Delay and EQ chain');
    assert.deepEqual(restoredChain.native.slots,savedChain,'applied library chain equals captured Delay/EQ chain');
    // Slot switches are presentation-only and preserve state/other slots/inputs.
    await evaluate(`window.delayFxRequests.calls.length=0`);
    await delayFocusSlot(1);
    await delayWaitUi((dom,native)=>dom.slot==='1'&&dom.focused&&!dom.enabled&&dom.preset===''&&!dom.sync
      &&delayNames.every(name=>delayOnStep(name,dom.values[name],delayDefaults[name]))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'EQ slot 1 shows Delay defaults without mutating state');
    assert.equal(await evaluate(`window.delayFxRequests.calls.length`),0,'switching to EQ slot sends no Delay request');
    await delayFocusSlot(0);
    await delayWaitUi(dom=>dom.slot==='0'&&dom.enabled&&dom.preset===''&&dom.sync&&dom.values.time===.25,'slot 0 restores Delay display');
    const afterSlotSwitch=await delaySnap();
    assert.deepEqual((({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(afterSlotSwitch.snap.mixer.inputs[0]),originalInput,'input Delay operations preserve InputId 0 router fields');
    assert.equal(JSON.stringify(afterSlotSwitch.snap.tracks[0].delay),originalTrackDelay,'input Delay controls preserve Loop track Delay settings');
    // Actual project save/open roundtrip restores Delay slot state and UI.
    if(afterSlotSwitch.snap.audioReady){
     const saveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'save',path:${JSON.stringify(delayProjectFile)},overwrite:true,generation:s.generation,expiresAt:Date.now()+4000});})()`);
     assert(saveReply.ok&&saveReply.queued,'Delay project save admitted: '+JSON.stringify(saveReply));
     let savedSnap;
     for(let n=0;n<300;++n){savedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy)break;await delay(100);}
     assert(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy,'Delay project save completed');
     const openReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'open',path:${JSON.stringify(delayProjectFile)},replace:false,generation:s.generation});})()`);
     assert(openReply.ok&&openReply.queued,'Delay project open admitted: '+JSON.stringify(openReply));
     let openedSnap;
     for(let n=0;n<400;++n){openedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady&&openedSnap.mixer?.inputs?.[0]?.fxSlots?.some(fx=>fx.slot===0&&fx.backend==='native:delay'&&fx.parameters?.time===.25))break;await delay(100);}
     assert(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady,'Delay project open completed');
     const reopenedSlots=delayNormalize(openedSnap.mixer.inputs[0].fxSlots);
     assert.deepEqual(reopenedSlots,savedChain,'project save/open restores Delay and EQ input FX slots');
     await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
     await delayFocusSlot(0);
     await delayWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&dom.values.time===.25&&dom.sync&&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:delay'&&fx.parameters.time===.25),'reopened project UI displays restored Delay slot');
     assert.equal(JSON.stringify(openedSnap.tracks?.[0]?.delay??null),originalTrackDelay,'project save/open preserves Loop track Delay settings');
    }
    console.log('PASS: actual WebView2 InputId 0 Delay controls appear only in the input tab, target the selected slot with exact generation-bound requests, preserve other slots/inputs/Loop track Delay settings and project reload state');
   }finally{
    try{await evaluate(`window.delayFxRequests?.restore()`);}catch{}
    try{fs.rmSync(delayProjectFile,{force:true});}catch{}
    try{
     const remaining=await evaluate(`AionNative.request({operation:'snapshot'})`);
     for(const preset of remaining.mixer?.presets||[]){
      if(!String(preset.name).startsWith(delayPrefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${Number(preset.id)},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=originalSlots.find(fx=>fx.slot===slot);
      let restore={backend:'empty'};
      if(original){
       restore={backend:original.backend,enabled:original.enabled};
       if(original.backend==='native:eq'||original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')restore.parameters=original.parameters;
       if((original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')&&original.preset)restore.preset=original.preset;
      }
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    try{await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.value=${JSON.stringify(originalSlotValue)};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);}catch{}
   }
  }
  // Actual InputId 0 native Drive controls through the real WebView2 DOM:
  // appear only in the input tab, target the selected slot with exact
  // generation-bound requests, preserve other slots/inputs/Loop track Drive
  // settings and project reload state.
  {
   const driveDefaults={amount:40,shape:.5,tone:4000,volume:.8,mix:1};
   const driveNames=['amount','shape','tone','volume','mix'];
   const driveSteps={amount:1,shape:.01,tone:100,volume:.01,mix:.01};
   const driveTape={amount:15,shape:.3,tone:5500,volume:.95,mix:.7};
   const driveTube={amount:20,shape:.5,tone:3000,volume:.9,mix:.8};
   const originalSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalSlots=originalSnap.mixer?.inputs?.[0]?.fxSlots||[];
   const originalInput=(({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(originalSnap.mixer?.inputs?.[0]||{});
   const originalTrackDrives=JSON.stringify(originalSnap.tracks?.[0]?.drives??null);
   const originalSlotValue=await evaluate(`document.getElementById('native-input-fx-slot').value`);
   const drivePrefix='UI DRV '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   const driveProjectFile=path.join(output,'native-ui-smoke-drive-'+Date.now().toString(36)+'.aionp');
   const driveNormalize=list=>(list||[]).filter(fx=>fx.backend&&fx.backend!=='empty').map(fx=>fx.backend==='native:drive'
    ?{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:Object.fromEntries(driveNames.map(name=>[name,fx.parameters?.[name]]))}
    :{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,parameters:fx.parameters}).sort((a,b)=>a.slot-b.slot);
   const driveSnap=async()=>{const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);return {snap,slots:driveNormalize(snap.mixer?.inputs?.[0]?.fxSlots)};};
   const driveUi=()=>evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot'),names=${JSON.stringify(driveNames)},panel=document.getElementById('native-input-fx-panel'),input=document.getElementById('inputTracksContainer');const ui={slot:s.value,focused:document.activeElement===s,enabled:el('native-input-drive-enabled').checked,preset:el('native-input-drive-preset').value,presetFocused:document.activeElement?.id==='native-input-drive-preset',active:document.activeElement?.id||'',inPanel:['native-input-drive-enabled','native-input-drive-preset',...names.flatMap(name=>['native-input-drive-'+name,'native-input-drive-'+name+'-value'])].every(id=>{const e=el(id);return !!e&&panel.contains(e)&&!input.querySelector('#'+id);}),values:{},texts:{}};for(const name of names){ui.values[name]=Number(el('native-input-drive-'+name).value);ui.texts[name]=el('native-input-drive-'+name+'-value').textContent;}return ui;})()`);
   const driveRequest=async(slot,fields)=>{const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(fields)}});})()`);assert(reply.ok,'drive fixture accepted: '+JSON.stringify(reply));};
   const driveWaitUi=async(predicate,label)=>{let dom,native;for(let n=0;n<180;++n){dom=await driveUi();native=await driveSnap();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native:native.slots}));};
   const driveFocusSlot=async slot=>{
    const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.focus();s.value='${slot}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(focused,'drive slot selector keeps focus while choosing placement '+slot);
   };
   const driveNear=(actual,expected,tolerance=1e-4)=>Math.abs(actual-expected)<=tolerance;
   const driveOnStep=(name,dom,native)=>Math.abs(dom-native)<=driveSteps[name]/2+1e-6;
   let drivePresetId=null;
   try{
    for(let slot=0;slot<4;++slot)await driveRequest(slot,{backend:'empty'});
    await driveRequest(1,{backend:'native:eq',enabled:true,parameters:{p1Freq:900,p1Gain:4}});
    await driveRequest(3,{backend:'native:drive',enabled:true,preset:'tube-warmth'});
    const trackDriveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'drive',track:0,effect:'distortion',action:'set',values:{amount:30,shape:0.4,tone:5000,volume:0.7,mix:0.8},generation:s.generation,expiresAt:Date.now()+3000});})()`);
    assert(trackDriveReply.ok&&trackDriveReply.queued,'track Drive fixture accepted: '+JSON.stringify(trackDriveReply));
    let trackDriveSet;
    for(let n=0;n<80;++n){trackDriveSet=await evaluate(`AionNative.request({operation:'snapshot'})`);if(Math.abs(trackDriveSet.tracks[0].drives.distortion.values.amount-30)<1e-6&&Math.abs(trackDriveSet.tracks[0].drives.distortion.values.tone-5000)<1e-6)break;await delay(50);}
    assert(Math.abs(trackDriveSet.tracks[0].drives.distortion.values.amount-30)<1e-6&&Math.abs(trackDriveSet.tracks[0].drives.distortion.values.tone-5000)<1e-6,'track Drive fixture committed');
    const trackDriveFixture=JSON.stringify(trackDriveSet.tracks[0].drives);
    const originalFixtureSlots=await driveSnap();
    await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
    assert(await evaluate(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0`),'input tab selected for Drive fixture');
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.driveFxRequests={calls:[],restore(){b.emitEvent=original;delete window.driveFxRequests;}};b.emitEvent=function(name,message){if(name==='__juce__invoke'){const request=message?.params?.[0];if(request?.operation==='mixer'&&request.action==='fx'){const {_aionSession,...clean}=request;window.driveFxRequests.calls.push(clean);}}return original.call(this,name,message);};})()`);
    await driveFocusSlot(0);
    const emptyUi=await driveWaitUi((dom,native)=>dom.slot==='0'&&dom.focused&&!dom.enabled&&dom.preset===''
      &&driveNames.every(name=>driveOnStep(name,dom.values[name],driveDefaults[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&dom.inPanel,'empty slot 0 shows Drive defaults/bypass in input panel');
    assert.deepEqual(emptyUi.native.slots,originalFixtureSlots.slots,'empty Drive fixture state reads baseline');
    assert.equal(await evaluate(`window.driveFxRequests.calls.length`),0,'selecting empty Drive slot sends no request');
    const beforePreset=await driveSnap();
    await evaluate(`(()=>{window.driveFxRequests.calls.length=0;const p=document.getElementById('native-input-drive-preset');p.focus();p.value='tape-saturate';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const presetApplied=await driveWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.preset==='tape-saturate'&&dom.presetFocused&&!dom.enabled
      &&changed?.backend==='native:drive'&&changed.enabled===false&&changed.preset==='tape-saturate'
      &&driveNames.every(name=>driveNear(changed.parameters[name],driveTape[name],1e-12)&&driveOnStep(name,dom.values[name],changed.parameters[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&JSON.stringify(others)===JSON.stringify(beforePreset.slots.filter(fx=>fx.slot!==0));
    },'Drive preset tape-saturate applies frozen native values with focus');
    await evaluate(`window.driveFxRequests.calls.length===1||(()=>{throw Error('expected one Drive preset request, got '+window.driveFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.driveFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforePreset.snap.generation,backend:'native:drive',preset:'tape-saturate'},'Drive preset sends exact generation-bound request');
    // A native rejection must release the focused optimistic selection, so
    // choosing the same preset again really retries rather than staying stuck.
    const beforeRejectedDrivePreset=await driveSnap();
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.inputDriveRejectFixture={count:0,restore(){b.emitEvent=original;delete window.inputDriveRejectFixture;}};b.emitEvent=function(name,message){const request=message?.params?.[0];if(name==='__juce__invoke'&&request?.operation==='mixer'&&request.action==='fx'&&request.backend==='native:drive'&&request.preset==='tube-warmth'&&window.inputDriveRejectFixture.count++===0)message={...message,params:[{...request,preset:'missing-drive-preset'}]};return original.call(this,name,message);};})()`);
    try{
     await evaluate(`(()=>{const p=document.getElementById('native-input-drive-preset');p.focus();p.value='tube-warmth';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
     await driveWaitUi((dom,native)=>dom.slot==='0'&&dom.presetFocused&&dom.preset==='tape-saturate'
       &&JSON.stringify(native.slots)===JSON.stringify(beforeRejectedDrivePreset.slots),'rejected input Drive preset restores native choice while focused');
     assert.equal(await evaluate(`window.inputDriveRejectFixture.count`),1,'one actual rejected Drive preset invocation');
    }finally{
     await evaluate(`window.inputDriveRejectFixture?.restore()`);
    }
    await evaluate(`(()=>{const p=document.getElementById('native-input-drive-preset');p.value='tube-warmth';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await driveWaitUi((dom,native)=>dom.slot==='0'&&dom.presetFocused&&dom.preset==='tube-warmth'
      &&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:drive'&&fx.preset==='tube-warmth'),
      'retrying the same rejected Drive preset applies natively');
    await evaluate(`(()=>{const p=document.getElementById('native-input-drive-preset');p.value='tape-saturate';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await driveWaitUi((dom,native)=>dom.slot==='0'&&dom.presetFocused&&dom.preset==='tape-saturate'
      &&JSON.stringify(native.slots)===JSON.stringify(beforeRejectedDrivePreset.slots),'Drive preset retry fixture restores prior chain');
    console.log('PASS: actual WebView2 rejected input Drive preset restores focused native choice and same-choice retry applies');
    const beforeAmount=await driveSnap();
    await evaluate(`(()=>{window.driveFxRequests.calls.length=0;const c=document.getElementById('native-input-drive-amount');c.focus();c.value='72';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const amountEdited=await driveWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-drive-amount'&&dom.preset===''&&dom.values.amount===72&&dom.texts.amount==='72.00'
      &&changed?.preset===''&&changed.parameters.amount===72&&driveNear(changed.parameters.tone,driveTape.tone,1e-12)
      &&JSON.stringify(others)===JSON.stringify(beforeAmount.slots.filter(fx=>fx.slot!==0));
    },'Drive manual amount edit resets preset and preserves focus');
    await evaluate(`window.driveFxRequests.calls.length===1||(()=>{throw Error('expected one Drive amount request, got '+window.driveFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.driveFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeAmount.snap.generation,backend:'native:drive',parameters:{amount:72}},'Drive amount edit sends exact generation-bound changed-field request');
    const beforeEnable=await driveSnap();
    await evaluate(`(()=>{window.driveFxRequests.calls.length=0;const c=document.getElementById('native-input-drive-enabled');c.focus();c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await driveWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0);
     return dom.slot==='0'&&dom.enabled&&dom.active==='native-input-drive-enabled'&&changed?.enabled===true&&changed.parameters.amount===72&&changed.preset==='';
    },'Drive enable stores native enabled state and preserves focus');
    assert.deepEqual(await evaluate(`window.driveFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeEnable.snap.generation,backend:'native:drive',enabled:true},'Drive enable sends exact generation-bound request');
    const savedChain=(await driveSnap()).slots;
    const saveDrive=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'savePreset',inputId:0,name:${JSON.stringify(drivePrefix+'Chain')},generation:s.generation});})()`);
    assert(saveDrive.ok&&saveDrive.preset?.id,'Drive chain preset saved');
    drivePresetId=Number(saveDrive.preset.id);
    assert(saveDrive.preset.fxSlots.some(fx=>fx.backend==='native:drive'&&fx.slot===0&&fx.enabled&&fx.parameters.amount===72),'Drive library preset captures Drive slot parameters');
    await driveRequest(0,{backend:'empty'});
    const mutated=await driveWaitUi(dom=>dom.slot==='0'&&!dom.enabled&&dom.preset===''&&driveOnStep('amount',dom.values.amount,driveDefaults.amount),'Drive slot cleared before preset apply');
    assert(!mutated.native.slots.some(fx=>fx.slot===0),'Drive chain cleared before preset apply');
    const applyUi=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${drivePresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(applyUi,'FX library preset selector keeps focus while applying Drive chain');
    const restoredChain=await driveWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&dom.values.amount===72
      &&JSON.stringify(native.slots)===JSON.stringify(savedChain),'FX library apply restores Drive and EQ chain');
    assert.deepEqual(restoredChain.native.slots,savedChain,'applied library chain equals captured Drive/EQ chain');
    await evaluate(`window.driveFxRequests.calls.length=0`);
    await driveFocusSlot(3);
    await driveWaitUi((dom,native)=>dom.slot==='3'&&dom.focused&&dom.enabled&&dom.preset==='tube-warmth'
      &&driveNames.every(name=>driveNear(dom.values[name],driveTube[name],1e-4))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'slot 3 shows its own native Drive state');
    assert.equal(await evaluate(`window.driveFxRequests.calls.length`),0,'switching to slot 3 sends no Drive request');
    await driveFocusSlot(1);
    await driveWaitUi((dom,native)=>dom.slot==='1'&&dom.focused&&!dom.enabled&&dom.preset===''
      &&driveNames.every(name=>driveOnStep(name,dom.values[name],driveDefaults[name]))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'EQ slot 1 shows Drive defaults without mutating state');
    assert.equal(await evaluate(`window.driveFxRequests.calls.length`),0,'switching to EQ slot sends no Drive request');
    await driveFocusSlot(0);
    await driveWaitUi(dom=>dom.slot==='0'&&dom.enabled&&dom.preset===''&&dom.values.amount===72,'slot 0 restores Drive display');
    const afterSlotSwitch=await driveSnap();
    assert.deepEqual(afterSlotSwitch.slots,savedChain,'slot switching preserves every input FX slot');
    assert.deepEqual((({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(afterSlotSwitch.snap.mixer.inputs[0]),originalInput,'input Drive operations preserve InputId 0 router fields');
    assert.equal(JSON.stringify(afterSlotSwitch.snap.tracks[0].drives),trackDriveFixture,'input Drive operations preserve Loop track Drive settings');
    if(afterSlotSwitch.snap.audioReady){
     const saveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'save',path:${JSON.stringify(driveProjectFile)},overwrite:true,generation:s.generation,expiresAt:Date.now()+4000});})()`);
     assert(saveReply.ok&&saveReply.queued,'Drive project save admitted: '+JSON.stringify(saveReply));
     let savedSnap;
     for(let n=0;n<300;++n){savedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy)break;await delay(100);}
     assert(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy,'Drive project save completed');
     const openReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'open',path:${JSON.stringify(driveProjectFile)},replace:false,generation:s.generation});})()`);
     assert(openReply.ok&&openReply.queued,'Drive project open admitted: '+JSON.stringify(openReply));
     let openedSnap;
     for(let n=0;n<400;++n){openedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady&&openedSnap.mixer?.inputs?.[0]?.fxSlots?.some(fx=>fx.slot===0&&fx.backend==='native:drive'&&fx.parameters?.amount===72))break;await delay(100);}
     assert(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady,'Drive project open completed');
     const reopenedSlots=driveNormalize(openedSnap.mixer.inputs[0].fxSlots);
     assert.deepEqual(reopenedSlots,savedChain,'project save/open restores Drive and EQ input FX slots');
     await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
     await driveFocusSlot(0);
     await driveWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&dom.values.amount===72
      &&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:drive'&&fx.enabled&&fx.parameters.amount===72),'reopened project UI displays restored Drive slot');
     assert.equal(JSON.stringify(openedSnap.tracks?.[0]?.drives??null),trackDriveFixture,'project save/open preserves Loop track Drive settings');
    }
    console.log('PASS: actual WebView2 InputId 0 Drive controls appear only in the input tab, target the selected slot with exact generation-bound requests, preserve other slots/inputs/Loop track Drive settings and project reload state');
   }finally{
    try{await evaluate(`window.driveFxRequests?.restore()`);}catch{}
    try{fs.rmSync(driveProjectFile,{force:true});}catch{}
    try{
     const remaining=await evaluate(`AionNative.request({operation:'snapshot'})`);
     for(const preset of remaining.mixer?.presets||[]){
      if(!String(preset.name).startsWith(drivePrefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${Number(preset.id)},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=originalSlots.find(fx=>fx.slot===slot);
      let restore={backend:'empty'};
      if(original){
       restore={backend:original.backend,enabled:original.enabled};
       if(original.backend==='native:eq'||original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')restore.parameters=original.parameters;
       if((original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')&&original.preset)restore.preset=original.preset;
      }
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    try{
     const originalDrives=JSON.parse(originalTrackDrives);
     if(originalDrives){
      for(const kind of ['distortion','overdrive','fuzz']){
       const original=originalDrives[kind];
       if(!original)continue;
       await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'drive',track:0,effect:${JSON.stringify(kind)},action:'set',values:${JSON.stringify(original.values)},generation:s.generation,expiresAt:Date.now()+3000});})()`);
       if(original.preset)await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'drive',track:0,effect:${JSON.stringify(kind)},action:'preset',preset:${JSON.stringify(original.preset)},generation:s.generation,expiresAt:Date.now()+3000});})()`);
       await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'drive',track:0,effect:${JSON.stringify(kind)},action:'enable',enabled:${!!original.enabled},generation:s.generation,expiresAt:Date.now()+3000});})()`);
      }
     }
    }catch{}
    try{await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.value=${JSON.stringify(originalSlotValue)};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);}catch{}
   }
  }
  // Actual InputId 0 native Reverb controls through the real WebView2 DOM:
  // fixed convolution engine controls only, per-slot state/focus/requests and
  // project save/open state preservation.
  {
   const revDefaults={volume:1,mix:.15,duration:1.2,decay:1.8,damp:20000,predelay:0};
   const revNames=['volume','mix','duration','decay','damp','predelay'];
   const revSteps={volume:.01,mix:.01,duration:.1,decay:.1,damp:100,predelay:.005};
   const revCathedral={volume:1.2,mix:.6,duration:3,decay:2,damp:4500,predelay:.06};
   const revHall={volume:1,mix:.5,duration:2.5,decay:1.8,damp:5500,predelay:.04};
   const originalSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalSlots=originalSnap.mixer?.inputs?.[0]?.fxSlots||[];
   const originalInput=(({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(originalSnap.mixer?.inputs?.[0]||{});
   const originalTrackReverb=JSON.stringify(originalSnap.tracks?.[0]?.reverb??null);
   const originalSlotValue=await evaluate(`document.getElementById('native-input-fx-slot').value`);
   const revPrefix='UI REV '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   const revProjectFile=path.join(output,'native-ui-smoke-reverb-'+Date.now().toString(36)+'.aionp');
   const revNormalize=list=>(list||[]).filter(fx=>fx.backend&&fx.backend!=='empty').map(fx=>fx.backend==='native:reverb'
    ?{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:Object.fromEntries(revNames.map(name=>[name,fx.parameters?.[name]]))}
    :{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:fx.parameters}).sort((a,b)=>a.slot-b.slot);
   const revSnap=async()=>{const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);return {snap,slots:revNormalize(snap.mixer?.inputs?.[0]?.fxSlots)};};
   const revUi=()=>evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot'),names=${JSON.stringify(revNames)},panel=document.getElementById('native-input-fx-panel'),input=document.getElementById('inputTracksContainer');const ui={slot:s.value,focused:document.activeElement===s,enabled:el('native-input-reverb-enabled').checked,preset:el('native-input-reverb-preset').value,presetFocused:document.activeElement?.id==='native-input-reverb-preset',active:document.activeElement?.id||'',inPanel:['native-input-reverb-enabled','native-input-reverb-preset',...names.flatMap(name=>['native-input-reverb-'+name,'native-input-reverb-'+name+'-value'])].every(id=>{const e=el(id);return !!e&&panel.contains(e)&&!input.querySelector('#'+id);}),values:{},texts:{}};for(const name of names){ui.values[name]=Number(el('native-input-reverb-'+name).value);ui.texts[name]=el('native-input-reverb-'+name+'-value').textContent;}return ui;})()`);
   const revRequest=async(slot,fields)=>{const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(fields)}});})()`);assert(reply.ok,'reverb fixture accepted: '+JSON.stringify(reply));};
   const revWaitUi=async(predicate,label)=>{let dom,native;for(let n=0;n<180;++n){dom=await revUi();native=await revSnap();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native:native.slots}));};
   const revFocusSlot=async slot=>{
    const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.focus();s.value='${slot}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(focused,'reverb slot selector keeps focus while choosing placement '+slot);
   };
   const revNear=(actual,expected,tolerance=1e-4)=>Math.abs(actual-expected)<=tolerance;
   const revOnStep=(name,dom,native)=>Math.abs(dom-native)<=revSteps[name]/2+1e-6;
   let revPresetId=null;
   try{
    for(let slot=0;slot<4;++slot)await revRequest(slot,{backend:'empty'});
    await revRequest(1,{backend:'native:eq',enabled:true,parameters:{p1Freq:900,p1Gain:4}});
    await revRequest(3,{backend:'native:reverb',enabled:true,preset:'hall'});
    const originalFixtureSlots=await revSnap();
    await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
    assert(await evaluate(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0`),'input tab selected for Reverb fixture');
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.reverbFxRequests={calls:[],restore(){b.emitEvent=original;delete window.reverbFxRequests;}};b.emitEvent=function(name,message){if(name==='__juce__invoke'){const request=message?.params?.[0];if(request?.operation==='mixer'&&request.action==='fx'){const {_aionSession,...clean}=request;window.reverbFxRequests.calls.push(clean);}}return original.call(this,name,message);};})()`);
    await revFocusSlot(0);
    const emptyUi=await revWaitUi((dom,native)=>dom.slot==='0'&&dom.focused&&!dom.enabled&&dom.preset===''
      &&revNames.every(name=>revOnStep(name,dom.values[name],revDefaults[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&dom.inPanel,'empty slot 0 shows Reverb defaults/bypass in input panel');
    assert.deepEqual(emptyUi.native.slots,originalFixtureSlots.slots,'empty Reverb fixture state reads baseline');
    assert.equal(await evaluate(`window.reverbFxRequests.calls.length`),0,'selecting empty Reverb slot sends no request');
    const beforePreset=await revSnap();
    await evaluate(`(()=>{window.reverbFxRequests.calls.length=0;const p=document.getElementById('native-input-reverb-preset');p.focus();p.value='cathedral';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const presetApplied=await revWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.preset==='cathedral'&&dom.presetFocused&&!dom.enabled
      &&changed?.backend==='native:reverb'&&changed.enabled===false&&changed.preset==='cathedral'
      &&revNames.every(name=>revNear(changed.parameters[name],revCathedral[name],1e-12)&&revOnStep(name,dom.values[name],changed.parameters[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&JSON.stringify(others)===JSON.stringify(beforePreset.slots.filter(fx=>fx.slot!==0));
    },'Reverb preset cathedral applies frozen convolution values with focus');
    await evaluate(`window.reverbFxRequests.calls.length===1||(()=>{throw Error('expected one Reverb preset request, got '+window.reverbFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.reverbFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforePreset.snap.generation,backend:'native:reverb',preset:'cathedral'},'Reverb preset sends exact generation-bound request');
    const beforeMix=await revSnap();
    await evaluate(`(()=>{window.reverbFxRequests.calls.length=0;const c=document.getElementById('native-input-reverb-mix');c.focus();c.value='0.72';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const mixEdited=await revWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-reverb-mix'&&dom.preset===''&&revNear(dom.values.mix,.72,1e-6)&&dom.texts.mix==='0.72'
      &&changed?.preset===''&&revNear(changed.parameters.mix,.72,1e-12)&&revNear(changed.parameters.duration,revCathedral.duration,1e-12)
      &&JSON.stringify(others)===JSON.stringify(beforeMix.slots.filter(fx=>fx.slot!==0));
    },'Reverb live mix edit resets preset and preserves focus');
    await evaluate(`window.reverbFxRequests.calls.length===1||(()=>{throw Error('expected one Reverb mix request, got '+window.reverbFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.reverbFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeMix.snap.generation,backend:'native:reverb',parameters:{mix:.72}},'Reverb mix edit sends exact generation-bound changed-field request');
    const beforeEnable=await revSnap();
    await evaluate(`(()=>{window.reverbFxRequests.calls.length=0;const c=document.getElementById('native-input-reverb-enabled');c.focus();c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await revWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0);
     return dom.slot==='0'&&dom.enabled&&dom.active==='native-input-reverb-enabled'&&changed?.enabled===true&&revNear(changed.parameters.mix,.72,1e-12)&&changed.preset==='';
    },'Reverb enable stores native enabled state and preserves focus');
    assert.deepEqual(await evaluate(`window.reverbFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeEnable.snap.generation,backend:'native:reverb',enabled:true},'Reverb enable sends exact generation-bound request');
    const savedChain=(await revSnap()).slots;
    const saveRev=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'savePreset',inputId:0,name:${JSON.stringify(revPrefix+'Chain')},generation:s.generation});})()`);
    assert(saveRev.ok&&saveRev.preset?.id,'Reverb chain preset saved');
    revPresetId=Number(saveRev.preset.id);
    assert(saveRev.preset.fxSlots.some(fx=>fx.backend==='native:reverb'&&fx.slot===0&&fx.enabled&&Math.abs(fx.parameters.mix-.72)<1e-12),'Reverb library preset captures Reverb slot parameters');
    await revRequest(0,{backend:'empty'});
    const mutated=await revWaitUi(dom=>dom.slot==='0'&&!dom.enabled&&dom.preset===''&&revOnStep('mix',dom.values.mix,revDefaults.mix),'Reverb slot cleared before preset apply');
    assert(!mutated.native.slots.some(fx=>fx.slot===0),'Reverb chain cleared before preset apply');
    const applyUi=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${revPresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(applyUi,'FX library preset selector keeps focus while applying Reverb chain');
    const restoredChain=await revWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&revNear(dom.values.mix,.72,1e-6)
      &&JSON.stringify(native.slots)===JSON.stringify(savedChain),'FX library apply restores Reverb and EQ chain');
    assert.deepEqual(restoredChain.native.slots,savedChain,'applied library chain equals captured Reverb/EQ chain');
    await evaluate(`window.reverbFxRequests.calls.length=0`);
    await revFocusSlot(3);
    await revWaitUi((dom,native)=>dom.slot==='3'&&dom.focused&&dom.enabled&&dom.preset==='hall'
      &&revNames.every(name=>revNear(dom.values[name],revHall[name],1e-4))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'slot 3 shows its own native Reverb state');
    assert.equal(await evaluate(`window.reverbFxRequests.calls.length`),0,'switching to slot 3 sends no Reverb request');
    await revFocusSlot(1);
    await revWaitUi((dom,native)=>dom.slot==='1'&&dom.focused&&!dom.enabled&&dom.preset===''
      &&revNames.every(name=>revOnStep(name,dom.values[name],revDefaults[name]))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'EQ slot 1 shows Reverb defaults without mutating state');
    assert.equal(await evaluate(`window.reverbFxRequests.calls.length`),0,'switching to EQ slot sends no Reverb request');
    await revFocusSlot(0);
    await revWaitUi(dom=>dom.slot==='0'&&dom.enabled&&dom.preset===''&&revNear(dom.values.mix,.72,1e-6),'slot 0 restores Reverb display');
    const afterSlotSwitch=await revSnap();
    assert.deepEqual(afterSlotSwitch.slots,savedChain,'slot switching preserves every input FX slot');
    assert.deepEqual((({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(afterSlotSwitch.snap.mixer.inputs[0]),originalInput,'input Reverb operations preserve InputId 0 router fields');
    assert.equal(JSON.stringify(afterSlotSwitch.snap.tracks[0].reverb),originalTrackReverb,'input Reverb operations preserve Loop track Reverb settings');
    if(afterSlotSwitch.snap.audioReady){
     const saveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'save',path:${JSON.stringify(revProjectFile)},overwrite:true,generation:s.generation,expiresAt:Date.now()+4000});})()`);
     assert(saveReply.ok&&saveReply.queued,'Reverb project save admitted: '+JSON.stringify(saveReply));
     let savedSnap;
     for(let n=0;n<300;++n){savedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy)break;await delay(100);}
     assert(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy,'Reverb project save completed');
     const openReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'open',path:${JSON.stringify(revProjectFile)},replace:false,generation:s.generation});})()`);
     assert(openReply.ok&&openReply.queued,'Reverb project open admitted: '+JSON.stringify(openReply));
     let openedSnap;
     for(let n=0;n<400;++n){openedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady&&openedSnap.mixer?.inputs?.[0]?.fxSlots?.some(fx=>fx.slot===0&&fx.backend==='native:reverb'&&Math.abs(fx.parameters?.mix-.72)<1e-12))break;await delay(100);}
     assert(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady,'Reverb project open completed');
     const reopenedSlots=revNormalize(openedSnap.mixer.inputs[0].fxSlots);
     assert.deepEqual(reopenedSlots,savedChain,'project save/open restores Reverb and EQ input FX slots');
     await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
     await revFocusSlot(0);
     await revWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&revNear(dom.values.mix,.72,1e-6)
      &&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:reverb'&&fx.enabled&&Math.abs(fx.parameters.mix-.72)<1e-12),'reopened project UI displays restored Reverb slot');
     assert.equal(JSON.stringify(openedSnap.tracks?.[0]?.reverb??null),originalTrackReverb,'project save/open preserves Loop track Reverb settings');
    }
    console.log('PASS: actual WebView2 InputId 0 Reverb controls appear only in the input tab, expose fixed convolution controls, target the selected slot with exact generation-bound requests, preserve other slots/inputs/Loop track Reverb settings and project reload state');
   }finally{
    try{await evaluate(`window.reverbFxRequests?.restore()`);}catch{}
    try{fs.rmSync(revProjectFile,{force:true});}catch{}
    try{
     const remaining=await evaluate(`AionNative.request({operation:'snapshot'})`);
     for(const preset of remaining.mixer?.presets||[]){
      if(!String(preset.name).startsWith(revPrefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${Number(preset.id)},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=originalSlots.find(fx=>fx.slot===slot);
      let restore={backend:'empty'};
      if(original){
       restore={backend:original.backend,enabled:original.enabled};
       if(original.backend==='native:eq'||original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')restore.parameters=original.parameters;
       if((original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')&&original.preset)restore.preset=original.preset;
      }
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    try{await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.value=${JSON.stringify(originalSlotValue)};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);}catch{}
   }
  }
  // Actual InputId 0 native Dusk controls through the real WebView2 DOM:
  // fixed existing Dusk controls/presets, per-slot state/focus/requests and
  // project save/open state preservation.
  {
   const duskDefaults={time:1500,grainMix:.2,grainSize:.5,haunt:0,shimmer:0,verbMix:.4,panSpeed:0,panDepth:.8};
   const duskNames=['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];
   const duskSteps={time:10,grainMix:.01,grainSize:.01,haunt:1,shimmer:.01,verbMix:.01,panSpeed:.1,panDepth:.1};
   const duskGhost={time:980,grainMix:.3,grainSize:.8,haunt:413,shimmer:0,verbMix:.5,panSpeed:0,panDepth:.8};
   const duskHorror={time:2500,grainMix:0,grainSize:.9,haunt:200,shimmer:0,verbMix:.5,panSpeed:.1,panDepth:.8};
   const originalSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalSlots=originalSnap.mixer?.inputs?.[0]?.fxSlots||[];
   const originalInput=(({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(originalSnap.mixer?.inputs?.[0]||{});
   const originalTrackDusk=JSON.stringify(originalSnap.tracks?.[0]?.dusk??null);
   const originalSlotValue=await evaluate(`document.getElementById('native-input-fx-slot').value`);
   const duskPrefix='UI DUSK '+Date.now().toString(36)+Math.random().toString(36).slice(2,5)+' ';
   const duskProjectFile=path.join(output,'native-ui-smoke-dusk-'+Date.now().toString(36)+'.aionp');
   const duskNormalize=list=>(list||[]).filter(fx=>fx.backend&&fx.backend!=='empty').map(fx=>fx.backend==='native:dusk'
    ?{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:Object.fromEntries(duskNames.map(name=>[name,fx.parameters?.[name]]))}
    :{slot:fx.slot,backend:fx.backend,enabled:fx.enabled,preset:fx.preset||'',parameters:fx.parameters}).sort((a,b)=>a.slot-b.slot);
   const duskSnap=async()=>{const snap=await evaluate(`AionNative.request({operation:'snapshot'})`);return {snap,slots:duskNormalize(snap.mixer?.inputs?.[0]?.fxSlots)};};
   const duskUi=()=>evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot'),names=${JSON.stringify(duskNames)},panel=document.getElementById('native-input-fx-panel'),input=document.getElementById('inputTracksContainer');const ui={slot:s.value,focused:document.activeElement===s,enabled:el('native-input-dusk-enabled').checked,preset:el('native-input-dusk-preset').value,presetFocused:document.activeElement?.id==='native-input-dusk-preset',active:document.activeElement?.id||'',inPanel:['native-input-dusk-enabled','native-input-dusk-preset',...names.flatMap(name=>['native-input-dusk-'+name,'native-input-dusk-'+name+'-value'])].every(id=>{const e=el(id);return !!e&&panel.contains(e)&&!input.querySelector('#'+id);}),values:{},texts:{}};for(const name of names){ui.values[name]=Number(el('native-input-dusk-'+name).value);ui.texts[name]=el('native-input-dusk-'+name+'-value').textContent;}return ui;})()`);
   const duskRequest=async(slot,fields)=>{const reply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(fields)}});})()`);assert(reply.ok,'dusk fixture accepted: '+JSON.stringify(reply));};
   const duskWaitUi=async(predicate,label)=>{let dom,native;for(let n=0;n<180;++n){dom=await duskUi();native=await duskSnap();if(predicate(dom,native))return {dom,native};await delay(50);}assert.fail(label+': '+JSON.stringify({dom,native:native.slots}));};
   const duskFocusSlot=async slot=>{
    const focused=await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.focus();s.value='${slot}';s.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===s;})()`);
    assert(focused,'dusk slot selector keeps focus while choosing placement '+slot);
   };
   const duskNear=(actual,expected,tolerance=1e-4)=>Math.abs(actual-expected)<=tolerance;
   const duskOnStep=(name,dom,native)=>Math.abs(dom-native)<=duskSteps[name]/2+1e-6;
   let duskPresetId=null;
   try{
    for(let slot=0;slot<4;++slot)await duskRequest(slot,{backend:'empty'});
    await duskRequest(1,{backend:'native:eq',enabled:true,parameters:{p1Freq:900,p1Gain:4}});
    await duskRequest(3,{backend:'native:dusk',enabled:true,preset:'ghost-choir'});
    const originalFixtureSlots=await duskSnap();
    await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
    assert(await evaluate(`document.getElementById('native-input-fx-panel').getBoundingClientRect().height>0`),'input tab selected for Dusk fixture');
    await evaluate(`(()=>{const b=window.__JUCE__.backend,original=b.emitEvent;window.duskFxRequests={calls:[],restore(){b.emitEvent=original;delete window.duskFxRequests;}};b.emitEvent=function(name,message){if(name==='__juce__invoke'){const request=message?.params?.[0];if(request?.operation==='mixer'&&request.action==='fx'){const {_aionSession,...clean}=request;window.duskFxRequests.calls.push(clean);}}return original.call(this,name,message);};})()`);
    await duskFocusSlot(0);
    const emptyUi=await duskWaitUi((dom,native)=>dom.slot==='0'&&dom.focused&&!dom.enabled&&dom.preset===''
      &&duskNames.every(name=>duskOnStep(name,dom.values[name],duskDefaults[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&dom.inPanel,'empty slot 0 shows Dusk defaults/bypass in input panel');
    assert.deepEqual(emptyUi.native.slots,originalFixtureSlots.slots,'empty Dusk fixture state reads baseline');
    assert.equal(await evaluate(`window.duskFxRequests.calls.length`),0,'selecting empty Dusk slot sends no request');
    const beforePreset=await duskSnap();
    await evaluate(`(()=>{window.duskFxRequests.calls.length=0;const p=document.getElementById('native-input-dusk-preset');p.focus();p.value='horror-drone';p.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    const presetApplied=await duskWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.preset==='horror-drone'&&dom.presetFocused&&!dom.enabled
      &&changed?.backend==='native:dusk'&&changed.enabled===false&&changed.preset==='horror-drone'
      &&duskNames.every(name=>duskNear(changed.parameters[name],duskHorror[name],1e-12)&&duskOnStep(name,dom.values[name],changed.parameters[name])&&dom.texts[name]===Number(dom.values[name]).toFixed(2))
      &&JSON.stringify(others)===JSON.stringify(beforePreset.slots.filter(fx=>fx.slot!==0));
    },'Dusk preset horror-drone applies frozen values with focus');
    await evaluate(`window.duskFxRequests.calls.length===1||(()=>{throw Error('expected one Dusk preset request, got '+window.duskFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.duskFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforePreset.snap.generation,backend:'native:dusk',preset:'horror-drone'},'Dusk preset sends exact generation-bound request');
    const beforeMix=await duskSnap();
    await evaluate(`(()=>{window.duskFxRequests.calls.length=0;const c=document.getElementById('native-input-dusk-grainMix');c.focus();c.value='0.64';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
    const mixEdited=await duskWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0),others=native.slots.filter(fx=>fx.slot!==0);
     return dom.slot==='0'&&dom.active==='native-input-dusk-grainMix'&&dom.preset===''&&duskNear(dom.values.grainMix,.64,1e-6)&&dom.texts.grainMix==='0.64'
      &&changed?.preset===''&&duskNear(changed.parameters.grainMix,.64,1e-12)&&duskNear(changed.parameters.grainSize,duskHorror.grainSize,1e-12)
      &&JSON.stringify(others)===JSON.stringify(beforeMix.slots.filter(fx=>fx.slot!==0));
    },'Dusk live grain mix edit resets preset and preserves focus');
    await evaluate(`window.duskFxRequests.calls.length===1||(()=>{throw Error('expected one Dusk mix request, got '+window.duskFxRequests.calls.length)})()`);
    assert.deepEqual(await evaluate(`window.duskFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeMix.snap.generation,backend:'native:dusk',parameters:{grainMix:.64}},'Dusk grain mix edit sends exact generation-bound changed-field request');
    const beforeEnable=await duskSnap();
    await evaluate(`(()=>{window.duskFxRequests.calls.length=0;const c=document.getElementById('native-input-dusk-enabled');c.focus();c.checked=true;c.dispatchEvent(new Event('change',{bubbles:true}));})()`);
    await duskWaitUi((dom,native)=>{
     const changed=native.slots.find(fx=>fx.slot===0);
     return dom.slot==='0'&&dom.enabled&&dom.active==='native-input-dusk-enabled'&&changed?.enabled===true&&duskNear(changed.parameters.grainMix,.64,1e-12)&&changed.preset==='';
    },'Dusk enable stores native enabled state and preserves focus');
    assert.deepEqual(await evaluate(`window.duskFxRequests.calls[0]`),{operation:'mixer',action:'fx',inputId:0,slot:0,generation:beforeEnable.snap.generation,backend:'native:dusk',enabled:true},'Dusk enable sends exact generation-bound request');
    const savedChain=(await duskSnap()).slots;
    const saveDusk=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'savePreset',inputId:0,name:${JSON.stringify(duskPrefix+'Chain')},generation:s.generation});})()`);
    assert(saveDusk.ok&&saveDusk.preset?.id,'Dusk chain preset saved');
    duskPresetId=Number(saveDusk.preset.id);
    assert(saveDusk.preset.fxSlots.some(fx=>fx.backend==='native:dusk'&&fx.slot===0&&fx.enabled&&Math.abs(fx.parameters.grainMix-.64)<1e-12),'Dusk library preset captures Dusk slot parameters');
    await duskRequest(0,{backend:'empty'});
    const mutated=await duskWaitUi(dom=>dom.slot==='0'&&!dom.enabled&&dom.preset===''&&duskOnStep('grainMix',dom.values.grainMix,duskDefaults.grainMix),'Dusk slot cleared before preset apply');
    assert(!mutated.native.slots.some(fx=>fx.slot===0),'Dusk chain cleared before preset apply');
    const applyUi=await evaluate(`(()=>{const p=document.getElementById('native-input-fx-preset');p.focus();p.value='${duskPresetId}';p.dispatchEvent(new Event('change',{bubbles:true}));return document.activeElement===p;})()`);
    assert(applyUi,'FX library preset selector keeps focus while applying Dusk chain');
    const restoredChain=await duskWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&duskNear(dom.values.grainMix,.64,1e-6)
      &&JSON.stringify(native.slots)===JSON.stringify(savedChain),'FX library apply restores Dusk and EQ chain');
    assert.deepEqual(restoredChain.native.slots,savedChain,'applied library chain equals captured Dusk/EQ chain');
    await evaluate(`window.duskFxRequests.calls.length=0`);
    await duskFocusSlot(3);
    await duskWaitUi((dom,native)=>dom.slot==='3'&&dom.focused&&dom.enabled&&dom.preset==='ghost-choir'
      &&duskNames.every(name=>duskNear(dom.values[name],duskGhost[name],1e-4))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'slot 3 shows its own native Dusk state');
    assert.equal(await evaluate(`window.duskFxRequests.calls.length`),0,'switching to slot 3 sends no Dusk request');
    await duskFocusSlot(1);
    await duskWaitUi((dom,native)=>dom.slot==='1'&&dom.focused&&!dom.enabled&&dom.preset===''
      &&duskNames.every(name=>duskOnStep(name,dom.values[name],duskDefaults[name]))&&JSON.stringify(native.slots)===JSON.stringify(savedChain),'EQ slot 1 shows Dusk defaults without mutating state');
    assert.equal(await evaluate(`window.duskFxRequests.calls.length`),0,'switching to EQ slot sends no Dusk request');
    await duskFocusSlot(0);
    await duskWaitUi(dom=>dom.slot==='0'&&dom.enabled&&dom.preset===''&&duskNear(dom.values.grainMix,.64,1e-6),'slot 0 restores Dusk display');
    const afterSlotSwitch=await duskSnap();
    assert.deepEqual(afterSlotSwitch.slots,savedChain,'slot switching preserves every input FX slot');
    assert.deepEqual((({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode})=>({trim,fader,pan,mute,solo,loopCaptureTap,sourceMode}))(afterSlotSwitch.snap.mixer.inputs[0]),originalInput,'input Dusk operations preserve InputId 0 router fields');
    assert.equal(JSON.stringify(afterSlotSwitch.snap.tracks[0].dusk),originalTrackDusk,'input Dusk operations preserve Loop track Dusk settings');
    if(afterSlotSwitch.snap.audioReady){
     const saveReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'save',path:${JSON.stringify(duskProjectFile)},overwrite:true,generation:s.generation,expiresAt:Date.now()+4000});})()`);
     assert(saveReply.ok&&saveReply.queued,'Dusk project save admitted: '+JSON.stringify(saveReply));
     let savedSnap;
     for(let n=0;n<300;++n){savedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy)break;await delay(100);}
     assert(savedSnap.projectSaveState==='saved'&&!savedSnap.projectSaveBusy,'Dusk project save completed');
     const openReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'project',action:'open',path:${JSON.stringify(duskProjectFile)},replace:false,generation:s.generation});})()`);
     assert(openReply.ok&&openReply.queued,'Dusk project open admitted: '+JSON.stringify(openReply));
     let openedSnap;
     for(let n=0;n<400;++n){openedSnap=await evaluate(`AionNative.request({operation:'snapshot'})`);if(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady&&openedSnap.mixer?.inputs?.[0]?.fxSlots?.some(fx=>fx.slot===0&&fx.backend==='native:dusk'&&Math.abs(fx.parameters?.grainMix-.64)<1e-12))break;await delay(100);}
     assert(openedSnap.projectOpenState==='opened'&&!openedSnap.projectOpenBusy&&openedSnap.audioReady,'Dusk project open completed');
     const reopenedSlots=duskNormalize(openedSnap.mixer.inputs[0].fxSlots);
     assert.deepEqual(reopenedSlots,savedChain,'project save/open restores Dusk and EQ input FX slots');
     await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
     await duskFocusSlot(0);
     await duskWaitUi((dom,native)=>dom.slot==='0'&&dom.enabled&&duskNear(dom.values.grainMix,.64,1e-6)
      &&native.slots.some(fx=>fx.slot===0&&fx.backend==='native:dusk'&&fx.enabled&&Math.abs(fx.parameters.grainMix-.64)<1e-12),'reopened project UI displays restored Dusk slot');
     assert.equal(JSON.stringify(openedSnap.tracks?.[0]?.dusk??null),originalTrackDusk,'project save/open preserves Loop track Dusk settings');
    }
    console.log('PASS: actual WebView2 InputId 0 Dusk controls appear only in the input tab, expose fixed native controls/presets, target the selected slot with exact generation-bound requests, preserve other slots/inputs/Loop track Dusk settings and project reload state');
   }finally{
    try{await evaluate(`window.duskFxRequests?.restore()`);}catch{}
    try{fs.rmSync(duskProjectFile,{force:true});}catch{}
    try{
     const remaining=await evaluate(`AionNative.request({operation:'snapshot'})`);
     for(const preset of remaining.mixer?.presets||[]){
      if(!String(preset.name).startsWith(duskPrefix))continue;
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'deletePreset',inputId:0,presetId:${Number(preset.id)},generation:s.generation});})()`);
     }
    }catch{}
    for(let slot=0;slot<4;++slot){
     try{
      const original=originalSlots.find(fx=>fx.slot===slot);
      let restore={backend:'empty'};
      if(original){
       restore={backend:original.backend,enabled:original.enabled};
       if(original.backend==='native:eq'||original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')restore.parameters=original.parameters;
       if((original.backend==='native:compressor'||original.backend==='native:delay'||original.backend==='native:drive'||original.backend==='native:reverb'||original.backend==='native:dusk')&&original.preset)restore.preset=original.preset;
      }
      await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({operation:'mixer',action:'fx',inputId:0,slot:${slot},generation:s.generation,...${JSON.stringify(restore)}});})()`);
     }catch{}
    }
    try{await evaluate(`(()=>{const s=document.getElementById('native-input-fx-slot');s.value=${JSON.stringify(originalSlotValue)};s.dispatchEvent(new Event('change',{bubbles:true}));})()`);}catch{}
   }
  }
  console.log('PASS: actual native input EQ enable/parameter controls, visible gain and generation-fenced shared state');
 console.log('PASS: actual native INPUT strip controls, loop capture DRY/WET selector, input/REC meters and persistent unmonitored-input warning/capture indicator');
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
   drones:document.querySelectorAll('#live-mastermix-container [id^=live_mm_slider_d_]').length,
   samplers:document.querySelectorAll('#live-mastermix-container [id^=live_mm_slider_s_]').length};})()`);
  assert(live.present&&live.masterMeterDisabled===null&&live.inputMeterDisabled===null&&live.handlers===0&&live.inputLabel==='INPUT 0'&&live.muteTitle.includes('mute')&&live.drones===0&&live.samplers===0,JSON.stringify(live));
  assert(live.masterMeterRole==='meter'&&typeof live.masterMeterText==='string'&&/^(CLIP|.* dBFS)$/.test(live.masterMeterText),'LIVE master meter is active with a live native reading: '+JSON.stringify({role:live.masterMeterRole,text:live.masterMeterText}));
  assert(live.masterMeterTitle.includes('pre-limiter')&&live.masterMeterTitle.includes('M-tap')&&live.masterMeterTitle.includes('performed'),'LIVE master meter describes the pre-limiter performed-mix reading: '+live.masterMeterTitle);
  assert.equal(live.masterMeterLabel,'Master pre-limiter performed mix level','LIVE master meter exposes its performed-mix aria-label');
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
 await evaluate(`document.querySelectorAll('.main-tab-btn')[1].click()`);
 assert(await evaluate(`document.getElementById('ws-drone').classList.contains('active')`));
 await evaluate(`document.querySelectorAll('.main-tab-btn')[0].click();document.querySelectorAll('.manual-tab-btn')[2].click()`);
 assert(await evaluate(`document.getElementById('manual-pt').classList.contains('active')`));
 await evaluate(`document.querySelectorAll('.manual-tab-btn')[0].click();document.getElementById('autoPlayAfterRecord').click()`);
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
   await evaluate(`window.savedBackendEmit=__JUCE__.backend.emitByBackend;window.transportFixture='armed';__JUCE__.backend.emitByBackend=function(event,payload){if(event==='__juce__complete'){const message=${nativeFixtureEnvelope};if(message.result?.tracks){Object.assign(message.result.tracks[0],{state:window.transportFixture,length:window.transportFixture==='armed'?0:512,scheduledFrame:message.result.syncFrame+message.result.sampleRate});}payload=JSON.stringify(message);}return window.savedBackendEmit.call(this,event,payload);}`);
   for(const state of ['armed','queued','stopping']){
     await evaluate(`window.transportFixture='${state}'`);
     const caption=state==='stopping'?'STOP NOW':'CANCEL';
     for(let n=0;n<40;++n){if(await evaluate(`document.getElementById('loop-action-0').textContent==='${caption}'`))break;await delay(50);}
     assert(await evaluate(`document.getElementById('loop-action-0').textContent==='${caption}'&&!document.getElementById('loop-action-0').disabled`),'Original '+state+' main control caption');
   }
   await evaluate(`window.transportFixture='armed';document.getElementById('loop-action-0').scrollIntoView({behavior:'instant',block:'center'})`);await delay(200);
   const rect=await evaluate(`(()=>{const r=document.getElementById('loop-action-0').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()`);
   await evaluate(`window.pointerTrace=[];window.tracePointer=e=>window.pointerTrace.push({type:e.type,target:e.target.id,id:e.pointerId,buttons:e.buttons,button:e.button,primary:e.isPrimary,at:performance.now()});window.oldPress=AionPerformance.prototype.press;AionPerformance.prototype.press=function(id,key){window.pointerTrace.push({type:'press',key,held:this.presses.has(key),state:this.actions.track(id)?.state});if(!window.testController){window.testController=this;window.oldAction=this.actions.action;window.oldHold=this.actions.hold;this.actions.action=id=>{window.pointerTrace.push({type:'action',state:this.actions.track(id)?.state});return window.oldAction(id);};this.actions.hold=(id,initialState,valid)=>{window.pointerTrace.push({type:'hold',state:this.actions.track(id)?.state,initialState});return window.oldHold(id,initialState,valid);};}return window.oldPress.call(this,id,key);};window.traceError=e=>window.pointerTrace.push({type:'error',message:e.message});window.addEventListener('error',window.traceError);for(const type of ['pointerdown','pointerup','pointercancel','lostpointercapture'])window.addEventListener(type,window.tracePointer,true);`);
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

   await evaluate(`for(const type of ['pointerdown','pointerup','pointercancel','lostpointercapture'])window.removeEventListener(type,window.tracePointer,true);AionPerformance.prototype.press=window.oldPress;if(window.testController){window.testController.actions.action=window.oldAction;window.testController.actions.hold=window.oldHold;}window.removeEventListener('error',window.traceError);delete window.oldPress;delete window.oldAction;delete window.oldHold;delete window.testController;delete window.traceError;delete window.tracePointer;delete window.pointerTrace`);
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
 assert.equal(await evaluate(`document.getElementById('native-input-fx-slot').value`),'3','slot selector remains on the user-chosen placement before reload');
 await call('Page.reload');
 for(let n=0;n<80;++n){if(await evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`))break;await delay(100);}
 await delay(200);
 let reloadedSlotUi,reloadedSlotNative;
 for(let n=0;n<120;++n){
  reloadedSlotNative=await evaluate(`AionNative.request({operation:'snapshot'})`);
  reloadedSlotUi=await evaluate(`(()=>{const el=id=>document.getElementById(id),s=el('native-input-fx-slot');return {slot:s.value,options:[...s.options].map(o=>o.value),enabled:el('native-input-eq-enabled').checked,lcFreq:Number(el('native-input-eq-lcFreq').value),p1Freq:Number(el('native-input-eq-p1Freq').value),p1Gain:Number(el('native-input-eq-p1Gain').value),hcFreq:Number(el('native-input-eq-hcFreq').value),gainText:el('native-input-eq-p1Gain-value').textContent,lsFreq:Number(el('native-input-eq-lsFreq').value),lsGain:Number(el('native-input-eq-lsGain').value),hsFreq:Number(el('native-input-eq-hsFreq').value),hsGain:Number(el('native-input-eq-hsGain').value),p3QText:el('native-input-eq-p3Q-value').textContent};})()`);
  const fx0=(reloadedSlotNative.mixer?.inputs?.[0]?.fxSlots||[]).find(fx=>fx.slot===0);
  if(reloadedSlotUi.slot==='0'&&reloadedSlotUi.options.join(',')==='0,1,2,3'&&reloadedSlotUi.enabled===!!fx0?.enabled&&reloadedSlotUi.lcFreq===Number(fx0?.parameters?.lcFreq??20)&&reloadedSlotUi.p1Freq===Number(fx0?.parameters?.p1Freq??1000)&&reloadedSlotUi.p1Gain===Number(fx0?.parameters?.p1Gain??0)&&reloadedSlotUi.hcFreq===Number(fx0?.parameters?.hcFreq??20000)&&reloadedSlotUi.lsFreq===Number(fx0?.parameters?.lsFreq??100)&&reloadedSlotUi.lsGain===Number(fx0?.parameters?.lsGain??0)&&reloadedSlotUi.hsFreq===Number(fx0?.parameters?.hsFreq??5000)&&reloadedSlotUi.hsGain===Number(fx0?.parameters?.hsGain??0)&&reloadedSlotUi.p3QText===Number(fx0?.parameters?.p3Q??.707).toFixed(2))break;
  await delay(50);
 }
 const reloadedFx0=(reloadedSlotNative.mixer?.inputs?.[0]?.fxSlots||[]).find(fx=>fx.slot===0);
 const reloadScope=await evaluate(`(()=>{const tab=document.getElementById('native-fx-tab-input-0'),panel=document.getElementById('native-input-fx-panel'),eq=document.getElementById('native-eq-enabled')?.closest('.retro-module');const before={tab:!!tab,panelVisible:!!panel&&panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0};if(tab)tab.click();const inputScope={panelVisible:!!panel&&panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0,slot:document.getElementById('native-input-fx-slot').value,controls:['native-input-fx-slot','native-input-eq-enabled','native-input-eq-p1Gain','native-input-fx-preset','native-input-eq-reset-flat','native-input-eq-clear-slot'].every(id=>document.getElementById(id)?.getBoundingClientRect().height>0)};document.querySelector('#fx-tabs-container button:nth-child(1)').click();const restored={panelVisible:!!panel&&panel.getBoundingClientRect().height>0,eqVisible:!!eq&&eq.getBoundingClientRect().height>0};return {before,inputScope,restored};})()`);
 assert(reloadScope.before.tab&&reloadScope.before.eqVisible&&!reloadScope.before.panelVisible,'reload starts in track scope with the input FX panel hidden and track effects visible');
 assert(reloadScope.inputScope.panelVisible&&!reloadScope.inputScope.eqVisible&&reloadScope.inputScope.controls,'reloaded input tab shows only the input FX editor and all of its controls');
 assert.equal(reloadScope.inputScope.slot,'0','reloaded input tab shows the reset local slot selector');
 assert(!reloadScope.restored.panelVisible&&reloadScope.restored.eqVisible,'loop tab after reload restores track scope visibility');
 console.log('PASS: actual WebView2 Effects Controls INPUT 0 tab keeps input FX controls out of INPUT, shows them only in the selected input tab, preserves input/track state across tab switches and restores track scope on reload');
 assert.equal(reloadedSlotUi.slot,'0','reload resets the local edited placement to slot 0');
 assert.equal(reloadedSlotUi.options.join(','),'0,1,2,3','reload preserves the four stable placement options');
 assert.equal(reloadedSlotUi.enabled,!!reloadedFx0?.enabled,'reload displays native slot 0 bypass state');
 assert.equal(reloadedSlotUi.lcFreq,Number(reloadedFx0?.parameters?.lcFreq??20),'reload displays native slot 0 low cut');
 assert.equal(reloadedSlotUi.p1Freq,Number(reloadedFx0?.parameters?.p1Freq??1000),'reload displays native slot 0 band frequency');
 assert.equal(reloadedSlotUi.p1Gain,Number(reloadedFx0?.parameters?.p1Gain??0),'reload displays native slot 0 band gain');
 assert.equal(reloadedSlotUi.hcFreq,Number(reloadedFx0?.parameters?.hcFreq??20000),'reload displays native slot 0 high cut');
 assert.equal(reloadedSlotUi.lsFreq,Number(reloadedFx0?.parameters?.lsFreq??100),'reload displays native slot 0 low shelf frequency');
 assert.equal(reloadedSlotUi.lsGain,Number(reloadedFx0?.parameters?.lsGain??0),'reload displays native slot 0 low shelf gain');
 assert.equal(reloadedSlotUi.hsFreq,Number(reloadedFx0?.parameters?.hsFreq??5000),'reload displays native slot 0 high shelf frequency');
 assert.equal(reloadedSlotUi.hsGain,Number(reloadedFx0?.parameters?.hsGain??0),'reload displays native slot 0 high shelf gain');
 assert.equal(reloadedSlotUi.p3QText,Number(reloadedFx0?.parameters?.p3Q??.707).toFixed(2),'reload displays native slot 0 third band Q');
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
 ws.close();
})().catch(e=>{console.error(e);debugSocket?.close();process.exitCode=1;});
