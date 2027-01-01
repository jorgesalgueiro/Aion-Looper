// Actual WebView2 regression for shared regular effect panels on InputId 0.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
(async()=>{
 let target;
 for(let n=0;n<100;n++){
  try{const targets=await(await fetch('http://127.0.0.1:9234/json')).json();target=targets.find(t=>t.type==='page'&&t.url.includes('juce.backend'));if(target)break;}catch{}
  await delay(150);
 }
 assert(target,'native WebView2 page');
 const ws=new WebSocket(target.webSocketDebuggerUrl);
 await new Promise((resolve,reject)=>{ws.addEventListener('open',resolve,{once:true});ws.addEventListener('error',reject,{once:true});});
 let id=0;const pending=new Map();
 ws.addEventListener('message',event=>{const reply=JSON.parse(event.data);pending.get(reply.id)?.(reply);});
 const call=(method,params={})=>new Promise((resolve,reject)=>{const seq=++id,timer=setTimeout(()=>{pending.delete(seq);reject(Error('CDP timeout '+method));},15000);pending.set(seq,reply=>{clearTimeout(timer);pending.delete(seq);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});ws.send(JSON.stringify({id:seq,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 const wait=async(expression,label,attempts=140)=>{for(let n=0;n<attempts;n++){if(await evaluate(expression))return;await delay(50);}throw Error('Timed out: '+label);};
 const request=async fields=>evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return AionNative.request({...${JSON.stringify(fields)},generation:s.generation});})()`);
 const edit=async(selector,value,event='change')=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.focus();e.value=${JSON.stringify(value)};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}));return e.value;})()`);
 let original,temporaryPreset,bypassPreset,visibilityPreset;
 try{
  await wait(`!!document.getElementById('native-input-fx-chain')&&!!document.getElementById('native-input-fx-panels')&&!!document.getElementById('native-fx-tab-input-0')`,'shared input FX mounted');
  await evaluate(`(()=>{document.querySelectorAll('.main-tab-btn')[0]?.click();document.getElementById('native-fx-tab-input-0')?.click();})()`);
  await wait(`document.getElementById('native-fx-tab-input-0')?.classList.contains('active')&&document.getElementById('native-input-fx-panel')?.getBoundingClientRect().height>0`,'input FX scope selected');
  // Fresh default layout renders all eleven QCATFODBKZG input placements,
  // including the native Arp Delay (A) and Overdrive (O) regular panels, with
  // unique per-placement IDs and live snapshot synchronization.
  await wait(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===11&&document.getElementById('native-input-fx-chain').value==='QCATFODBKZG'`,'eleven default input FX placements rendered');
  await wait(`document.querySelector('#native-input-0-fx-2-native-arp-enabled')?.disabled===false&&document.querySelector('#native-input-0-fx-3-native-distortion-enabled')?.disabled===false&&document.querySelector('#native-input-0-fx-4-native-fuzz-enabled')?.disabled===false&&document.querySelector('#native-input-0-fx-5-native-overdrive-enabled')?.disabled===false&&document.querySelectorAll('#native-input-0-fx-5-native-overdrive-controls .slider-container').length===4`,'default Arp Delay and drive-family panels ready');
  const defaultLayout=await evaluate(`(()=>{
   const panels=[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')];
   const ids=[...document.querySelectorAll('#native-input-fx-panels [id]')].map(e=>e.id);
   const prefixed=panels.every(w=>{const slot=w.dataset.inputSlot;return [...w.querySelectorAll('[id]')].every(e=>e.id.startsWith('native-input-0-fx-'+slot+'-'));});
   return {
    chain:document.getElementById('native-input-fx-chain').value,
    links:[...document.querySelectorAll('#native-input-fx-links .effect-link')].map(link=>({letter:link.dataset.letter,backend:link.dataset.backend,text:link.textContent,slot:link.dataset.slot})),
    placements:panels.map(w=>({slot:Number(w.dataset.inputSlot),backend:w.dataset.backend,effect:w.dataset.effect,key:w.querySelector('.retro-module')?.dataset.effectKey,scope:w.querySelector('.retro-module')?.dataset.fxScope,inputSlot:w.querySelector('.retro-module')?.dataset.inputSlot,driveKind:w.querySelector('.retro-module')?.dataset.driveKind||'',visible:w.getBoundingClientRect().height>0,status:w.querySelector('.input-fx-placement-state')?.textContent})),
    ids,unique:new Set(ids).size===ids.length,prefixed,
    arp:{enabled:!!document.querySelector('#native-input-0-fx-2-native-arp-enabled'),preset:!!document.querySelector('#native-input-0-fx-2-sel_arpDelay'),voicing:!!document.querySelector('#native-input-0-fx-2-native-arp-voicing'),sync:!!document.querySelector('#native-input-0-fx-2-arpDelaySync'),stay:!!document.querySelector('#native-input-0-fx-2-arpDelayStay'),time:!!document.querySelector('#native-input-0-fx-2-arpDelayTime'),controls:document.querySelectorAll('#native-input-0-fx-2-native-arp-controls .slider-container').length},
    overdrive:{enabled:!!document.querySelector('#native-input-0-fx-5-native-overdrive-enabled'),preset:!!document.querySelector('#native-input-0-fx-5-sel_overdrive'),drive:!!document.querySelector('#native-input-0-fx-5-overdriveDrive'),tone:!!document.querySelector('#native-input-0-fx-5-overdriveTone'),volume:!!document.querySelector('#native-input-0-fx-5-overdriveVolume'),mix:!!document.querySelector('#native-input-0-fx-5-overdriveMix'),controls:document.querySelectorAll('#native-input-0-fx-5-native-overdrive-controls .slider-container').length}
   };
  })()`);
  assert.equal(defaultLayout.chain,'QCATFODBKZG','fresh default input FX chain field');
  assert.deepEqual(defaultLayout.placements.map(p=>p.backend),['native:eq','native:compressor','native:arpDelay','native:drive','native:fuzz','native:overdrive','native:delay','native:reverb','native:dusk','native:zigZ','native:griz'],'fresh default input placements follow QCATFODBKZG backends');
  assert.deepEqual(defaultLayout.placements.map(p=>p.effect),['eq','compressor','arpDelay','drive','fuzz','overdrive','delay','reverb','dusk','zigZ','griz'],'fresh default input placements use expected shared panels');
  assert.deepEqual(defaultLayout.placements.map(p=>p.slot),[...Array(11).keys()],'fresh default input placements have unique slots zero through ten');
  assert(defaultLayout.placements.every((p,i)=>p.scope==='input'&&p.inputSlot===String(i)&&p.visible&&p.status==='BYPASSED'),'all eleven default input panels are visible bypassed input scopes: '+JSON.stringify(defaultLayout.placements));
  assert.deepEqual(defaultLayout.links.map(link=>link.letter),['Q','C','A','T','F','O','D','B','K','Z','G'],'fresh default input strip links follow QCATFODBKZG');
  assert.deepEqual(defaultLayout.links.map(link=>link.backend),['native:eq','native:compressor','native:arpDelay','native:drive','native:fuzz','native:overdrive','native:delay','native:reverb','native:dusk','native:zigZ','native:griz'],'fresh default input strip links map every backend');
  assert(defaultLayout.ids.length>0&&defaultLayout.unique&&defaultLayout.prefixed,'default eleven input placements have unique per-slot IDs: '+JSON.stringify({count:defaultLayout.ids.length,unique:defaultLayout.unique,prefixed:defaultLayout.prefixed}));
  assert(defaultLayout.arp.enabled&&defaultLayout.arp.preset&&defaultLayout.arp.voicing&&defaultLayout.arp.sync&&defaultLayout.arp.stay&&defaultLayout.arp.time&&defaultLayout.arp.controls===9,'default input Arp Delay panel renders its regular controls: '+JSON.stringify(defaultLayout.arp));
  assert(defaultLayout.overdrive.enabled&&defaultLayout.overdrive.preset&&defaultLayout.overdrive.drive&&defaultLayout.overdrive.tone&&defaultLayout.overdrive.volume&&defaultLayout.overdrive.mix&&defaultLayout.overdrive.controls===4,'default input Overdrive panel renders its regular controls: '+JSON.stringify(defaultLayout.overdrive));
  assert(defaultLayout.placements[5].driveKind==='overdrive'&&defaultLayout.placements[5].key==='overdrive','default input Overdrive panel uses the overdrive drive kind');
  // Edit every remaining default placement through its regular panel control
  // and verify both DOM and native snapshot synchronization before restoring.
  const defaultEdits=[
   {slot:0,backend:'native:eq',selector:'#native-input-0-fx-0-eqP1Gain',key:'p1Gain',value:'4.5',restore:'0'},
   {slot:1,backend:'native:compressor',selector:'#native-input-0-fx-1-compressorRatio',key:'ratio',value:'6',restore:'4'},
   {slot:3,backend:'native:drive',selector:'#native-input-0-fx-3-distortionAmount',key:'amount',value:'63',restore:'40'},
   {slot:4,backend:'native:fuzz',selector:'#native-input-0-fx-4-fuzzGain',key:'gain',value:'31',restore:'45'},
   {slot:6,backend:'native:delay',selector:'#native-input-0-fx-6-delayRepetitions',key:'repetitions',value:'6',restore:'4'},
   {slot:7,backend:'native:reverb',selector:'#native-input-0-fx-7-reverbMix',key:'mix',value:'0.35',restore:'0.15'},
   {slot:8,backend:'native:dusk',selector:'#native-input-0-fx-8-duskTime',key:'time',value:'1800',restore:'1500'},
   {slot:9,backend:'native:zigZ',selector:'#native-input-0-fx-9-zigZRate',key:'rate',value:'8',restore:'4'},
   {slot:10,backend:'native:griz',selector:'#native-input-0-fx-10-grizRate',key:'rate',value:'6',restore:'4'}
  ];
  for(const item of defaultEdits){
   const snapshotCondition=(target)=>`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(entry=>entry.slot===${item.slot});if(!fx||fx.backend!==${JSON.stringify(item.backend)}||Math.abs(Number(fx.parameters?.[${JSON.stringify(item.key)}])-${target})>1e-6)return false;const control=document.querySelector(${JSON.stringify(item.selector)});return !!control&&Math.abs(Number(control.value)-${target})<1e-6;})()`;
   await edit(item.selector,item.value,'input');
   await wait(snapshotCondition(item.value),'default placement '+item.slot+' edit syncs snapshot');
   await edit(item.selector,item.restore,'input');
   await wait(snapshotCondition(item.restore),'default placement '+item.slot+' restore syncs snapshot');
  }
  const restoredDefault=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.deepEqual(restoredDefault.mixer.inputs[0].fxSlots.map(fx=>fx.slot),[...Array(11).keys()],'restored default input placements keep all eleven slots');
  // Edit the real default Arp Delay placement (enable, time, voicing) and
  // observe both panel/strip/snapshot synchronization; then restore defaults.
  await evaluate(`(()=>{const e=document.querySelector('#native-input-0-fx-2-native-arp-enabled');if(!e.checked){e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));}})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.backend==='native:arpDelay'&&fx.enabled===true&&document.querySelector('#native-input-0-fx-2-native-arp-enabled')?.checked===true&&document.querySelector('#native-input-fx-links input[data-slot="2"]')?.checked===true&&document.querySelector('#native-input-0-fx-2-state')?.textContent==='ACTIVE';})()`,'default Arp Delay enabled from panel syncs snapshot and strip');
  await edit('#native-input-0-fx-2-arpDelayTime','0.75','input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.backend==='native:arpDelay'&&Math.abs(Number(fx.parameters?.time)-0.75)<1e-6&&Math.abs(Number(document.querySelector('#native-input-0-fx-2-arpDelayTime')?.value)-0.75)<1e-6;})()`,'default Arp Delay time edit syncs snapshot');
  await edit('#native-input-0-fx-2-native-arp-voicing','loose');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.backend==='native:arpDelay'&&fx.voicing==='loose'&&document.querySelector('#native-input-0-fx-2-native-arp-voicing')?.value==='loose';})()`,'default Arp Delay voicing edit syncs snapshot');
  // Edit the real default Overdrive placement (enable, drive, tone) and restore.
  await evaluate(`(()=>{const e=document.querySelector('#native-input-0-fx-5-native-overdrive-enabled');if(!e.checked){e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));}})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===5);return fx?.backend==='native:overdrive'&&fx.enabled===true&&document.querySelector('#native-input-0-fx-5-native-overdrive-enabled')?.checked===true&&document.querySelector('#native-input-fx-links input[data-slot="5"]')?.checked===true&&document.querySelector('#native-input-0-fx-5-state')?.textContent==='ACTIVE';})()`,'default Overdrive enabled from panel syncs snapshot and strip');
  await edit('#native-input-0-fx-5-overdriveDrive','18','input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===5);return fx?.backend==='native:overdrive'&&Math.abs(Number(fx.parameters?.drive)-18)<1e-6&&Math.abs(Number(document.querySelector('#native-input-0-fx-5-overdriveDrive')?.value)-18)<1e-6;})()`,'default Overdrive drive edit syncs snapshot');
  await edit('#native-input-0-fx-5-overdriveTone','3200','input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===5);const other=s.mixer.inputs[0].fxSlots.find(item=>item.slot===3);return fx?.backend==='native:overdrive'&&Math.abs(Number(fx.parameters?.tone)-3200)<1e-6&&document.querySelector('#native-input-0-fx-3-native-distortion-enabled')?.checked===false&&other?.enabled===false;})()`,'default Overdrive tone edit syncs snapshot without touching Distortion');
  const editedDefault=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(editedDefault.mixer.inputs[0].fxSlots.find(item=>item.slot===5).parameters.tone,3200,'Overdrive tone edit persisted in native snapshot');
  // Restore the default bypassed values before the existing chain-layout cases.
  await evaluate(`(()=>{const e=document.querySelector('#native-input-0-fx-5-native-overdrive-enabled');if(e.checked){e.checked=false;e.dispatchEvent(new Event('change',{bubbles:true}));}})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===5);return fx?.backend==='native:overdrive'&&fx.enabled===false;})()`,'Overdrive restored to bypassed');
  await edit('#native-input-0-fx-5-overdriveDrive','8','input');
  await edit('#native-input-0-fx-5-overdriveTone','6000','input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===5);return fx?.backend==='native:overdrive'&&Math.abs(Number(fx.parameters?.drive)-8)<1e-6&&Math.abs(Number(fx.parameters?.tone)-6000)<1e-6;})()`,'Overdrive defaults restored');
  await evaluate(`(()=>{const e=document.querySelector('#native-input-0-fx-2-native-arp-enabled');if(e.checked){e.checked=false;e.dispatchEvent(new Event('change',{bubbles:true}));}})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.backend==='native:arpDelay'&&fx.enabled===false;})()`,'Arp Delay restored to bypassed');
  await edit('#native-input-0-fx-2-native-arp-voicing','original');
  await edit('#native-input-0-fx-2-arpDelayTime','0.4','input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===2);return fx?.backend==='native:arpDelay'&&fx.voicing==='original'&&Math.abs(Number(fx.parameters?.time)-0.4)<1e-6;})()`,'Arp Delay defaults restored');
  await evaluate(`(()=>{document.querySelectorAll('.main-tab-btn')[4]?.click();document.getElementById('native-inputs-tab-btn')?.click();})()`);
  await wait(`document.getElementById('ws-inputs-plugins')?.classList.contains('active')&&document.getElementById('native-inputs-panel')?.classList.contains('active')&&document.getElementById('inputTracksContainer')?.getBoundingClientRect().height>0`,'Inputs workspace strip visible for focus interactions');
  original=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(original.mixer.inputs[0].fxSlots.length,11,'fresh input chain exposes all eleven real native placements');
  assert.equal(original.hostedEffectChain.order,'QCATFODBKZG','fresh input chain reports QCATFODBKZG');
  assert(original.mixer.inputs[0].fxSlots.every(fx=>fx.enabled===false),'fresh default input placements stay bypassed');
  const originalTrackFx=JSON.stringify(original.tracks.map(t=>({equalizer:t.equalizer,compressor:t.compressor,delay:t.delay,drives:t.drives,reverb:t.reverb,dusk:t.dusk})));
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QCDT'})).ok);
  await wait(`document.getElementById('native-input-fx-chain').value==='QCDT'`,'letter links');
  assert.deepEqual(JSON.parse(await evaluate(`JSON.stringify([...document.querySelectorAll('#native-input-fx-links button')].map(e=>[e.dataset.letter,e.textContent]))`)),
   [['Q','eQ'],['C','Comp'],['D','Dlay'],['T','disTr']],'input effect row owns only chain members in chain order with regular labels/toggles');
  assert.equal(await evaluate(`document.querySelectorAll('#native-input-fx-links input[data-placed="true"]').length`),4,'placed effects mark exactly their own row toggles');
  assert.equal(await evaluate(`document.getElementById('native-input-fx-chain').maxLength`),256,'input chain field matches loop-track bounded text input');
  assert(await evaluate(`[...document.getElementById('native-input-chain-preset').options].some(o=>o.value==='factory:Vocal Air'&&o.textContent==='[CHAIN] Vocal Air')`),'unsupported factory chain presets are shown honestly, not silently filtered');
  assert(await evaluate(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value===''&&o.textContent==='FULL PRESET')`),'input FULL PRESET selector keeps the loop-track placeholder');
  await wait(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===4`,'four shared regular panels');
  const layout=await evaluate(`(()=>{const input=document.getElementById('inputTracksContainer'),panel=document.getElementById('native-input-fx-panel'),wrappers=[...panel.querySelectorAll('.input-fx-placement')];const ids=[...panel.querySelectorAll('[id]')].map(e=>e.id);return {
   activeTab:document.getElementById('native-fx-tab-input-0').classList.contains('active'),
   panelVisible:panel.getBoundingClientRect().height>0,
   inStrip:['native-input-fx-chain','native-input-chain-preset','native-input-fx-preset','native-input-fx-links'].every(id=>!!input.querySelector('#'+id)),
   noLegacy:!document.querySelector('[id^="native-input-eq-"],[id^="native-input-compressor-"],[id^="native-input-delay-"],[id^="native-input-drive-"],[id^="native-input-reverb-"],[id^="native-input-dusk-"]'),
   effects:wrappers.map(w=>({slot:w.dataset.inputSlot,backend:w.dataset.backend,key:w.dataset.effect,scope:w.querySelector('.retro-module')?.dataset.fxScope,visible:w.getBoundingClientRect().height>0})),
   eqCanvas:!!document.querySelector('#native-input-0-fx-0-eqCanvas'),
   compressorCurve:!!document.querySelector('#native-input-0-fx-1-compCurveCanvas'),
   compressorPreset:!!document.querySelector('#native-input-0-fx-1-sel_compressor'),
   delaySync:!!document.querySelector('#native-input-0-fx-2-delaySync'),
   drivePreset:!!document.querySelector('#native-input-0-fx-3-sel_distortion'),
   uniqueIds:new Set(ids).size===ids.length};})()`);
  assert(layout.activeTab&&layout.panelVisible&&layout.inStrip&&layout.noLegacy&&layout.uniqueIds,JSON.stringify(layout));
  assert(layout.effects.map(e=>e.key).join(',')==='eq,compressor,delay,drive');
  assert(layout.effects.every(e=>e.scope==='input'&&e.visible),'shared regular input panels are visible');
  assert(layout.eqCanvas&&layout.compressorCurve&&layout.compressorPreset&&layout.delaySync&&layout.drivePreset,'shared regular controls and canvases exist on input placements');
  const a11y=await evaluate(`[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')].map(w=>{const label=w.querySelector('.input-fx-placement-header > span'),status=w.querySelector('.input-fx-placement-state');return {slot:Number(w.dataset.inputSlot),name:w.getAttribute('aria-label'),header:label?.textContent,state:status?.textContent,stateLabel:status?.getAttribute('aria-label'),role:status?.getAttribute('role'),live:status?.getAttribute('aria-live')};})`);
  assert.deepEqual(a11y.map(item=>item.name),['Input 0 FX placement 1 EQ (Q)','Input 0 FX placement 2 Compressor (C)','Input 0 FX placement 3 Delay (D)','Input 0 FX placement 4 Distortion (T)'],'each placement section has an accessible name matching its visible effect header: '+JSON.stringify(a11y));
  assert.deepEqual(a11y.map(item=>item.header),['FX 1 · EQ (Q)','FX 2 · Compressor (C)','FX 3 · Delay (D)','FX 4 · Distortion (T)'],'visible placement headers are unchanged: '+JSON.stringify(a11y.map(item=>item.header)));
  assert(a11y.every((item,index)=>item.state&&item.role==='status'&&item.live==='polite'&&item.stateLabel===`Input 0 FX placement ${index+1} ${item.state}`),'placement status spans are polite status regions with matching accessible labels: '+JSON.stringify(a11y));
  const idleStatus=await evaluate(`(async()=>{const statuses=[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement-state')];let mutations=0;const observer=new MutationObserver(records=>{mutations+=records.length;});for(const status of statuses)observer.observe(status,{attributes:true,childList:true,characterData:true,subtree:true});await new Promise(resolve=>setTimeout(resolve,400));observer.disconnect();return {count:statuses.length,mutations};})()`);
  assert.equal(idleStatus.count,4,'placement status live regions are observed');
  assert.equal(idleStatus.mutations,0,'unchanged snapshot polls do not mutate placement status live regions');
  const nestedA11y=await evaluate(`(()=>{const placements=[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')];const controls=placements.map(w=>({slot:Number(w.dataset.inputSlot),enabled:w.querySelector('input[id$="-enabled"]')?.getAttribute('aria-label'),preset:w.querySelector('select.effect-preset-select[aria-label$=" preset"]')?.getAttribute('aria-label'),labelText:w.querySelector('.module-header label')?.textContent.trim(),header:w.querySelector('.input-fx-placement-header > span')?.textContent,resetTitle:w.querySelector('button[id$="-reset"]')?.title||''}));const loopEnabled=document.getElementById('native-eq-enabled'),loopPreset=document.getElementById('sel_eq'),loopReset=document.getElementById('native-eq-reset');return {controls,loopTrack:{enabled:loopEnabled?.getAttribute('aria-label')??null,preset:loopPreset?.getAttribute('aria-label')??null,reset:loopReset?.getAttribute('aria-label')??null},eqFirstOption:document.querySelector('#native-input-0-fx-0-sel_eq option')?.textContent};})()`);
  assert.deepEqual(nestedA11y.controls.map(item=>item.enabled),['Input 0 FX placement 1 EQ enabled','Input 0 FX placement 2 Compressor enabled','Input 0 FX placement 3 Delay enabled','Input 0 FX placement 4 Distortion enabled'],'each input placement enabled checkbox has a distinct placement-specific accessible name: '+JSON.stringify(nestedA11y.controls));
  assert.deepEqual(nestedA11y.controls.map(item=>item.preset),['Input 0 FX placement 1 EQ preset','Input 0 FX placement 2 Compressor preset','Input 0 FX placement 3 Delay preset','Input 0 FX placement 4 Distortion preset'],'each input placement preset selector has a distinct placement-specific accessible name: '+JSON.stringify(nestedA11y.controls));
  assert.deepEqual(nestedA11y.controls.map(item=>item.labelText),['eQ','Comp','Dly','distortion'],'visible effect toggle labels are unchanged: '+JSON.stringify(nestedA11y.controls.map(item=>item.labelText)));
  assert.deepEqual(nestedA11y.controls.map(item=>item.header),['FX 1 · EQ (Q)','FX 2 · Compressor (C)','FX 3 · Delay (D)','FX 4 · Distortion (T)'],'visible placement headers remain unchanged');
  assert.equal(nestedA11y.eqFirstOption,'Load Preset...','visible EQ preset option text is unchanged');
  assert.deepEqual(nestedA11y.loopTrack,{enabled:null,preset:'EQ Preset',reset:null},'shared loop-track panel markup and existing aria-labels are unchanged');
  // The chain owns membership/order: an omitted effect has no link or toggle,
  // and only chain members render in numbered slots.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'Q'})).ok);
  await wait(`document.getElementById('native-input-fx-chain').value==='Q'&&document.querySelectorAll('#native-input-fx-links .effect-link').length===1&&document.querySelector('#native-input-fx-links button[data-backend="native:eq"]')?.textContent==='eQ'`,'single chain member keeps only its own link');
  assert.equal(await evaluate(`!!document.querySelector('#native-input-fx-links input[data-backend="native:compressor"]')`),false,'omitted compressor has no link or checkbox');
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QCDT'})).ok);
  await wait(`document.getElementById('native-input-fx-chain').value==='QCDT'`,'full chain before input placement checks');
  await edit('#native-input-fx-chain','QCDTQCDTQCDTQ');
  assert.equal(await evaluate(`document.getElementById('native-input-fx-chain').value`),'QCDT','over-capacity input chain is rejected without truncating existing placements');
  assert.equal(await evaluate(`document.querySelectorAll('#native-input-fx-links input[data-placed="true"]').length`),4,'rejected over-capacity chain keeps exactly its existing toggles');
  // Regular input controls target only their explicit input placement.
  const beforeComp=await evaluate(`AionNative.request({operation:'snapshot'})`);
  const beforeEq=JSON.stringify(beforeComp.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0));
  await wait(`document.querySelector('#native-input-0-fx-1-native-compressor-enabled')?.disabled===false`,'input Compressor ready');
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-1-compressorThreshold');c.focus();c.value='-25';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return fx?.backend==='native:compressor'&&fx.parameters?.threshold===-25;})()`,'compressor placement edit');
  let state=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===1).parameters.threshold,-25,'regular input Compressor control edits its own placement');
  assert.equal(JSON.stringify(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0)),beforeEq,'Compressor edit cannot redirect to EQ placement');
  // Independent duplicate placements through separate regular shared panels.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'TTQ'})).ok);
  await wait(`[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')].map(w=>w.dataset.effect).join(',')==='drive,drive,eq'`,'duplicate shared panels');
  await wait(`document.querySelector('#native-input-0-fx-0-native-distortion-enabled')?.disabled===false&&document.querySelector('#native-input-0-fx-1-native-distortion-enabled')?.disabled===false`,'duplicate input Drive ready');
  await wait(`document.querySelector('#native-input-0-fx-0-distortionAmount')?.getAttribute('aria-label')==='Input 0 FX placement 1 Distortion Amount'&&document.querySelector('#native-input-0-fx-1-distortionAmount')?.getAttribute('aria-label')==='Input 0 FX placement 2 Distortion Amount'`,'duplicate input Drive slider accessible names');
  const duplicateDriveA11y=await evaluate(`(()=>{const root=document.getElementById('native-input-fx-panels'),q=(slot,sel)=>document.querySelector('#native-input-0-fx-'+slot+'-'+sel)?.getAttribute('aria-label');return {enabled:[q(0,'native-distortion-enabled'),q(1,'native-distortion-enabled')],preset:[q(0,'sel_distortion'),q(1,'sel_distortion')],amount:[q(0,'distortionAmount'),q(1,'distortionAmount')],headers:[...root.querySelectorAll('.input-fx-placement[data-effect="drive"] .input-fx-placement-header > span:not(.input-fx-placement-state)')].map(e=>e.textContent)};})()`);
  assert.deepEqual(duplicateDriveA11y.enabled,['Input 0 FX placement 1 Distortion enabled','Input 0 FX placement 2 Distortion enabled'],'duplicate Drive enabled checkboxes keep distinct placement names');
  assert.deepEqual(duplicateDriveA11y.preset,['Input 0 FX placement 1 Distortion preset','Input 0 FX placement 2 Distortion preset'],'duplicate Drive preset selectors keep distinct placement names');
  assert.deepEqual(duplicateDriveA11y.amount,['Input 0 FX placement 1 Distortion Amount','Input 0 FX placement 2 Distortion Amount'],'duplicate Drive sliders keep distinct placement names');
  assert.deepEqual(duplicateDriveA11y.headers,['FX 1 · Distortion (T)','FX 2 · Distortion (T)'],'duplicate Drive visible headers remain unchanged');
  const beforeDuplicate=await evaluate(`AionNative.request({operation:'snapshot'})`);
  const firstDriveAmount=beforeDuplicate.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0).parameters.amount;
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-1-distortionAmount');c.focus();c.value='63';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return fx?.backend==='native:drive'&&fx.parameters.amount===63;})()`,'second duplicate drive edit');
  state=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===1).parameters.amount,63,'second duplicate placement targeted');
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0).parameters.amount,firstDriveAmount,'first duplicate placement unchanged');
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-2-eqP1Gain');c.focus();c.value='4.5';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-1-distortionAmount');c.focus();c.value='64';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1);return fx?.parameters?.amount===64;})()`,'duplicate drive retained');
  state=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===1).parameters.amount,64,'other placement edits cannot redirect duplicate controls');
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0).parameters.amount,firstDriveAmount,'first duplicate untouched by other edits');
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===2).parameters.p1Gain,4.5,'EQ placement edit landed on its own slot');
  // Letter link reveals its shared regular panel below the pinned mixer/header.
  await evaluate(`document.querySelector('#native-input-fx-links button[data-slot="2"]').click()`);
  await wait(`(()=>{const w=document.querySelector('.input-fx-placement[data-input-slot="2"]'),sticky=document.querySelector('.sticky-top');if(!w)return false;const r=w.getBoundingClientRect(),s=sticky.getBoundingClientRect();return r.top>=s.bottom-2&&r.top<innerHeight;})()`,'letter link reveals shared panel below sticky header');
  // Rejected focused chain restores native order; chain-only preset preserves settings.
  await edit('#native-input-fx-chain','R');
  assert.equal(await evaluate(`document.getElementById('native-input-fx-chain').value`),'TTQ','focused rejected chain restores native order');
  const saved=await request({operation:'mixer',action:'savePreset',inputId:0,name:'shared-layout-'+Date.now()});
  assert(saved.ok);temporaryPreset=Number(saved.preset.id);
  await wait(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value==='${temporaryPreset}')`,'saved full preset option');
  await edit('#native-input-fx-chain','QTT');
  await wait(`document.getElementById('native-input-fx-chain').value==='QTT'`,'chain reorder QTT');
  await edit('#native-input-chain-preset','preset:'+temporaryPreset);
  await wait(`document.getElementById('native-input-fx-chain').value==='TTQ'`,'chain-only preset restores order');
  state=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===1).parameters.amount,64,'chain-only recall preserves current duplicate settings');
  const finalState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(JSON.stringify(finalState.tracks.map(t=>({equalizer:t.equalizer,compressor:t.compressor,delay:t.delay,drives:t.drives,reverb:t.reverb,dusk:t.dusk}))),originalTrackFx,'shared input panel edits leave loop track FX unchanged');
  const output=path.resolve(__dirname,'../build/input-ui-codex');fs.mkdirSync(output,{recursive:true});
  await evaluate(`(()=>{document.querySelectorAll('.main-tab-btn')[4]?.click();document.getElementById('native-inputs-tab-btn')?.click();})()`);
  await wait(`document.getElementById('ws-inputs-plugins')?.classList.contains('active')&&document.getElementById('native-inputs-panel')?.classList.contains('active')&&document.getElementById('inputTracksContainer')?.getBoundingClientRect().height>0`,'Inputs workspace visible for input strip screenshot');
  await evaluate(`(()=>{const e=document.getElementById('inputTracksContainer');e.style.scrollMarginTop=(Math.ceil(document.querySelector('.sticky-top').getBoundingClientRect().height)+16)+'px';e.scrollIntoView({behavior:'instant',block:'start'});})()`);await delay(200);
  let screenshot=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});fs.writeFileSync(path.join(output,'input-strip.png'),Buffer.from(screenshot.data,'base64'));
  await evaluate(`(()=>{const e=document.getElementById('native-input-fx-panel');e.style.scrollMarginTop=(Math.ceil(document.querySelector('.sticky-top').getBoundingClientRect().height)+16)+'px';e.scrollIntoView({behavior:'instant',block:'start'});})()`);await delay(200);
  screenshot=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});fs.writeFileSync(path.join(output,'input-effects.png'),Buffer.from(screenshot.data,'base64'));
  // Repeated chain rebuilds destroy detached panels and their global window
  // blur/pagehide/slider listeners instead of accumulating them.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:''})).ok);
  await wait(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===0&&document.querySelectorAll('#native-input-fx-links input').length===0`,'empty input FX layout has no links without chain members');
  await evaluate(`(()=>{const tracked=new Set(['blur','pagehide','pointerup','pointercancel','keyup']);const add=window.addEventListener,remove=window.removeEventListener;const audit=window.__fxListenerAudit={adds:0,removes:0};window.addEventListener=function(type,fn,options){if(tracked.has(type))++audit.adds;return add.call(this,type,fn,options);};window.removeEventListener=function(type,fn,options){if(tracked.has(type))++audit.removes;return remove.call(this,type,fn,options);};window.__fxRestoreListeners=()=>{window.addEventListener=add;window.removeEventListener=remove;};})()`);
  try{
   for(let cycle=0;cycle<4;++cycle){
    for(const order of ['QCDT','TTQ','BBKK','QCDT']){
     assert((await request({operation:'mixer',action:'chain',inputId:0,order})).ok);
     await wait(`document.getElementById('native-input-fx-chain').value===${JSON.stringify(order)}&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===${order.length}`,'rebuild input FX '+order);
     const driveCount=(order.match(/T/g)||[]).length;
     if(driveCount)await wait(`document.querySelectorAll('#native-input-fx-panels .retro-module[data-effect-key="drive"] input[type="range"]').length===${driveCount*5}`,'drive controls ready');
     if(order==='QCDT'){
      await evaluate(`(()=>{const input=document.querySelector('#native-input-0-fx-0-eqP1Gain');window.__detachedBlur=0;if(input)input.blur=()=>{++window.__detachedBlur;};})()`);
     }
    }
    const beforeClear=await evaluate(`window.__fxListenerAudit.adds-window.__fxListenerAudit.removes`);
    assert(beforeClear>0,'rebuilt panels register global listeners');
    assert((await request({operation:'mixer',action:'chain',inputId:0,order:''})).ok);
    await wait(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===0&&document.querySelectorAll('#native-input-fx-links input').length===0`,'cleared input FX layout has no links without chain members');
    const afterClear=await evaluate(`(()=>{const delta=window.__fxListenerAudit.adds-window.__fxListenerAudit.removes;window.dispatchEvent(new Event('blur'));return {delta,detachedBlur:window.__detachedBlur||0};})()`);
    assert.equal(afterClear.delta,0,'destroyed input panels leave no global window listeners behind');
    assert.equal(afterClear.detachedBlur,0,'detached input panel controls receive no blur work');
   }
   const audit=await evaluate(`({adds:window.__fxListenerAudit.adds,removes:window.__fxListenerAudit.removes})`);
   assert(audit.adds>0&&audit.adds===audit.removes,JSON.stringify(audit));
  }finally{
   await evaluate(`window.__fxRestoreListeners?.();delete window.__fxRestoreListeners;delete window.__fxListenerAudit;delete window.__detachedBlur;`);
  }
  // Rapid bypass toggles use immediate checkbox intent while preserving the
  // placement generation/expectedBackend guards for every dispatch.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QCDT'})).ok);
  await wait(`document.getElementById('native-input-fx-chain').value==='QCDT'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===4`,'rapid toggle layout');
  const setEqEnabled=async enabled=>{
   assert((await request({operation:'mixer',action:'fx',inputId:0,slot:0,backend:'native:eq',expectedBackend:'native:eq',enabled})).ok);
   await wait(`document.querySelector('#native-input-0-fx-0-native-eq-enabled')?.checked===${enabled}&&document.querySelector('#native-input-fx-links input[data-slot="0"]')?.checked===${enabled}`,'EQ bypass baseline '+enabled);
   const state=await evaluate(`(()=>{const status=document.querySelector('#native-input-0-fx-0-state');return {text:status?.textContent,label:status?.getAttribute('aria-label'),enabled:status?.dataset.enabled,role:status?.getAttribute('role'),live:status?.getAttribute('aria-live')};})()`);
   assert.equal(state.text,enabled?'ACTIVE':'BYPASSED','placement status announces the native bypass state');
   assert.equal(state.label,`Input 0 FX placement 1 ${state.text}`,'placement status accessible label follows the bypass state');
   assert.equal(state.enabled,String(enabled),'placement status colour flag follows the bypass state');
   assert(state.role==='status'&&state.live==='polite','placement status keeps its live status semantics after bypass changes');
  };
  const rapidDouble=async(selector,label)=>{
   const result=await evaluate(`(async()=>{const t=document.querySelector(${JSON.stringify(selector)});if(!t)throw Error('Missing '+${JSON.stringify(selector)});const start=t.checked;t.checked=!start;t.dispatchEvent(new Event('change',{bubbles:true}));t.checked=start;t.dispatchEvent(new Event('change',{bubbles:true}));const s=await AionNative.request({operation:'snapshot'});return {start,checked:t.checked,enabled:s.mixer.inputs[0].fxSlots.find(fx=>fx.slot===0)?.enabled};})()`);
   assert.equal(result.enabled,result.start,label+' honours both immediate checkbox intents');
   assert.equal(result.checked,result.start,label+' keeps the immediate checkbox state');
   await delay(180);
   const settled=await evaluate(`({panel:document.querySelector('#native-input-0-fx-0-native-eq-enabled')?.checked,strip:document.querySelector('#native-input-fx-links input[data-slot="0"]')?.checked})`);
   assert.equal(settled.panel,result.start,label+' panel stays at final native state');
   assert.equal(settled.strip,result.start,label+' strip stays at final native state');
  };
  for(const baseline of [false,true]){
   await setEqEnabled(baseline);
   await rapidDouble('#native-input-0-fx-0-native-eq-enabled','panel bypass double toggle');
   await setEqEnabled(baseline);
   await rapidDouble('#native-input-fx-links input[data-slot="0"]','strip bypass double toggle');
  }
  // A settled bypass intent must expire against a later authoritative full
  // preset apply on the same chain layout, both through the shared selector
  // and through a direct native apply before the next poll.
  await setEqEnabled(true);
  const bypassSaved=await request({operation:'mixer',action:'savePreset',inputId:0,name:'bypass-layout-'+Date.now()});
  assert(bypassSaved.ok);bypassPreset=Number(bypassSaved.preset.id);
  assert.equal(bypassSaved.preset.fxSlots.find(fx=>fx.slot===0)?.enabled,true,'same-layout full preset stores opposite enabled EQ');
  await wait(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value==='${bypassPreset}')`,'saved bypass-layout preset option');
  const presetOverridesBypass=async mode=>{
   const start=await evaluate(`(async()=>{
    const s=await AionNative.request({operation:'snapshot'});
    const toggle=document.querySelector(${JSON.stringify(mode==='ui'?'#native-input-0-fx-0-native-eq-enabled':'#native-input-fx-links input[data-slot="0"]')});
    if(!toggle)throw Error('Missing EQ bypass toggle');
    const start=toggle.checked;toggle.checked=!start;toggle.dispatchEvent(new Event('change',{bubbles:true}));
    if(${JSON.stringify(mode==='ui')}){
     const select=document.getElementById('native-input-fx-preset');
     select.value='${bypassPreset}';select.dispatchEvent(new Event('change',{bubbles:true}));
    }else{
     const reply=await AionNative.request({operation:'mixer',action:'applyPreset',inputId:0,presetId:${bypassPreset},generation:s.generation});
     if(!reply.ok)throw Error(reply.error||'applyPreset rejected');
    }
    return start;
   })()`);
   assert.equal(start,true,mode+' preset override starts from enabled bypass');
   await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0&&item.backend==='native:eq');return fx?.enabled===true&&document.querySelector('#native-input-0-fx-0-native-eq-enabled')?.checked===true&&document.querySelector('#native-input-fx-links input[data-slot="0"]')?.checked===true;})()`,'full preset overrides settled bypass intent '+mode);
   const aligned=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0&&item.backend==='native:eq');return {native:fx?.enabled,panel:document.querySelector('#native-input-0-fx-0-native-eq-enabled')?.checked,strip:document.querySelector('#native-input-fx-links input[data-slot="0"]')?.checked,layout:document.getElementById('native-input-fx-chain').value};})()`);
   assert.deepEqual({native:aligned.native,panel:aligned.panel,strip:aligned.strip},{native:true,panel:true,strip:true},'panel and strip checkboxes match native enabled after '+mode+' preset');
   assert.equal(aligned.layout,'QCDT','same-layout full preset keeps chain layout');
  };
  await presetOverridesBypass('ui');
  await setEqEnabled(true);
  await presetOverridesBypass('native');
  // Input EQ preset persistence: native apply, manual edit clearing and failed-request restore.
  await wait(`document.querySelector('#native-input-0-fx-0-sel_eq')?.disabled===false`,'input EQ preset ready');
  await evaluate(`(()=>{const s=document.getElementById('native-input-0-fx-0-sel_eq'),e=document.querySelector('#native-input-0-fx-0-native-eq-enabled');if(!e.checked){e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));}})()`);
  await edit('#native-input-0-fx-0-sel_eq','Drums');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0&&item.backend==='native:eq');const strip=document.getElementById('native-input-fx-scope-active-count'),scope=document.getElementById('native-input-fx-scope-active-count');return fx?.preset==='Drums'&&Math.abs(fx.parameters?.p1Gain+4)<1e-4&&document.querySelector('#native-input-0-fx-0-sel_eq')?.value==='Drums'&&document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')==='Input 0 FX placement 1 ACTIVE · Drums'&&strip?.title.includes('FX 1 Q: Drums')&&scope?.title.includes('FX 1 Q: Drums')&&strip?.getAttribute('aria-label')===strip?.title&&scope?.getAttribute('aria-label')===strip?.title;})()`,'input EQ preset apply persisted in header, tooltips and accessible names');
  assert.equal(await evaluate(`document.activeElement===document.getElementById('native-input-0-fx-0-sel_eq')`),true,'input EQ preset apply keeps focused selector ownership');
  const eqPresetCurve=await evaluate(`AionNative.request({operation:'equalizer',action:'curve',inputId:0,slot:0})`);
  assert(eqPresetCurve.ok&&eqPresetCurve.equalizer?.preset==='Drums','input EQ curve settings expose stored preset name');
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-0-eqP1Gain');c.focus();c.value='5';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0&&item.backend==='native:eq');const strip=document.getElementById('native-input-fx-scope-active-count'),scope=document.getElementById('native-input-fx-scope-active-count');return fx?.preset===''&&fx.parameters?.p1Gain===5&&document.querySelector('#native-input-0-fx-0-sel_eq')?.value===''&&document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE'&&document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')==='Input 0 FX placement 1 ACTIVE'&&!strip?.title.includes('Drums')&&strip?.getAttribute('aria-label')===strip?.title&&!strip?.getAttribute('aria-label')?.includes('Drums')&&scope?.getAttribute('aria-label')===strip?.getAttribute('aria-label');})()`,'manual input EQ edit clears displayed/stored preset from selector, header, tooltip and accessible names');
  assert.equal(await evaluate(`document.activeElement===document.querySelector('#native-input-0-fx-0-eqP1Gain')`),true,'manual input EQ edit clearing keeps focused slider ownership');
  await edit('#native-input-0-fx-0-sel_eq','Drums');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0&&item.backend==='native:eq');return fx?.preset==='Drums'&&document.querySelector('#native-input-0-fx-0-sel_eq')?.value==='Drums'&&document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 1 Q: Drums');})()`,'input EQ preset reapplied before rejection');
  const failedEqRestore=await evaluate(`(async()=>{
   const select=document.querySelector('#native-input-0-fx-0-sel_eq');
   const original=window.AionEqPresetValues;
   window.AionEqPresetValues=name=>name==='Rejected Preset'?{lcFreq:20}:original(name);
   const option=document.createElement('option');option.value='Rejected Preset';option.textContent='Rejected Preset';select.add(option);
   select.focus();select.value='Rejected Preset';select.dispatchEvent(new Event('change',{bubbles:true}));
   for(let n=0;n<80;++n){if(select.value==='Drums')break;await new Promise(resolve=>setTimeout(resolve,50));}
   const ok=select.value==='Drums';
   option.remove();window.AionEqPresetValues=original;
   const s=await AionNative.request({operation:'snapshot'});
   const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0&&item.backend==='native:eq');
   const strip=document.getElementById('native-input-fx-scope-active-count'),scope=document.getElementById('native-input-fx-scope-active-count'),status=document.querySelector('#native-input-0-fx-0-state');
   return {ok,value:select.value,focused:document.activeElement===select,preset:fx?.preset,p1Gain:fx?.parameters?.p1Gain,header:status?.textContent,statusLabel:status?.getAttribute('aria-label'),title:strip?.title,label:strip?.getAttribute('aria-label'),scopeLabel:scope?.getAttribute('aria-label')};
  })()`);
  assert(failedEqRestore.ok&&failedEqRestore.value==='Drums'&&failedEqRestore.focused&&failedEqRestore.preset==='Drums'&&Math.abs(failedEqRestore.p1Gain+4)<1e-4&&failedEqRestore.header==='ACTIVE · Drums'&&failedEqRestore.statusLabel==='Input 0 FX placement 1 ACTIVE · Drums'&&failedEqRestore.title.includes('FX 1 Q: Drums')&&failedEqRestore.label===failedEqRestore.title&&failedEqRestore.scopeLabel===failedEqRestore.title&&!failedEqRestore.label.includes('Rejected Preset'),'failed native input EQ preset request restores the stored selection, header, tooltip and accessible names: '+JSON.stringify(failedEqRestore));
  // Duplicate placements keep independent stored-preset visibility through
  // apply, manual edit clearing, full preset recall and chain-only recall.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QQ'})).ok,'duplicate EQ layout setup');
  await wait(`[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')].map(w=>w.dataset.effect).join(',')==='eq,eq'&&document.querySelector('#native-input-0-fx-1-sel_eq')?.disabled===false`,'duplicate EQ panels ready');
  const duplicateEqA11y=await evaluate(`(()=>{const placements=[...document.querySelectorAll('#native-input-fx-panels .input-fx-placement')];return {enabled:placements.map(w=>w.querySelector('input[id$="-native-eq-enabled"]')?.getAttribute('aria-label')),preset:placements.map(w=>w.querySelector('select[id$="-sel_eq"]')?.getAttribute('aria-label')),headers:placements.map(w=>w.querySelector('.input-fx-placement-header > span')?.textContent),visibleLabel:placements[0].querySelector('.module-header label')?.textContent.trim()};})()`);
  assert.deepEqual(duplicateEqA11y.enabled,['Input 0 FX placement 1 EQ enabled','Input 0 FX placement 2 EQ enabled'],'duplicate EQ enabled checkboxes keep distinct placement names');
  assert.deepEqual(duplicateEqA11y.preset,['Input 0 FX placement 1 EQ preset','Input 0 FX placement 2 EQ preset'],'duplicate EQ preset selectors keep distinct placement names');
  assert.deepEqual(duplicateEqA11y.headers,['FX 1 · EQ (Q)','FX 2 · EQ (Q)'],'duplicate EQ visible headers remain unchanged');
  assert.equal(duplicateEqA11y.visibleLabel,'eQ','duplicate EQ visible toggle label remains unchanged');
  await evaluate(`(()=>{for(const slot of [0,1]){const e=document.querySelector('#native-input-0-fx-'+slot+'-native-eq-enabled');if(!e.checked){e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));}}})()`);
  await wait(`document.querySelectorAll('#native-input-fx-links input[data-backend="native:eq"]').length===2&&[...document.querySelectorAll('#native-input-fx-links input[data-backend="native:eq"]')].every(t=>t.checked===true)&&(async()=>{const s=await AionNative.request({operation:'snapshot'});const eq=s.mixer.inputs[0].fxSlots.filter(fx=>fx.backend==='native:eq');return eq.length===2&&eq.every(fx=>fx.enabled);})()`,'duplicate EQ placements enabled');
  await edit('#native-input-0-fx-0-sel_eq','Drums');
  await edit('#native-input-0-fx-1-sel_eq','Bass');
  await wait(`document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-1-state')?.textContent==='ACTIVE · Bass'&&document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')==='Input 0 FX placement 1 ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-1-state')?.getAttribute('aria-label')==='Input 0 FX placement 2 ACTIVE · Bass'&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 1 Q: Drums')&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 2 Q: Bass')&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title&&document.getElementById('native-input-fx-scope-active-count')?.title===document.getElementById('native-input-fx-scope-active-count')?.title&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title`,'duplicate EQ stored presets shown independently in headers, tooltips and accessible names');
  const visibilitySaved=await request({operation:'mixer',action:'savePreset',inputId:0,name:'preset-visible-'+Date.now()});
  assert(visibilitySaved.ok,'duplicate EQ preset visibility fixture saved');visibilityPreset=Number(visibilitySaved.preset.id);
  await wait(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value==='${visibilityPreset}')`,'preset visibility fixture option');
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-1-eqP1Gain');c.focus();c.value='4.5';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-1-state')?.textContent==='ACTIVE'&&document.querySelector('#native-input-0-fx-1-state')?.getAttribute('aria-label')==='Input 0 FX placement 2 ACTIVE'&&(document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 1 Q: Drums'))&&!document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 2 Q: Bass')&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')`,'duplicate EQ manual edit clears only target preset header, tooltip and accessible names');
  await edit('#native-input-fx-preset',String(visibilityPreset));
  await wait(`document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-1-state')?.textContent==='ACTIVE · Bass'&&document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')==='Input 0 FX placement 1 ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-1-state')?.getAttribute('aria-label')==='Input 0 FX placement 2 ACTIVE · Bass'&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 1 Q: Drums')&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 2 Q: Bass')&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title`,'full preset recall restores duplicate stored presets in headers, tooltips and accessible names');
  assert.equal(await evaluate(`document.activeElement===document.getElementById('native-input-fx-preset')`),true,'full preset recall keeps focused preset selector ownership');
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'Q'})).ok,'single EQ chain before order-only recall');
  await wait(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===1&&document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')==='Input 0 FX placement 1 ACTIVE · Drums'&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 1 Q: Drums')&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title`,'single EQ keeps stored preset header, tooltip and accessible names');
  await edit('#native-input-chain-preset','preset:'+visibilityPreset);
  await wait(`document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===2&&document.querySelector('#native-input-0-fx-0-state')?.textContent==='ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-0-state')?.getAttribute('aria-label')==='Input 0 FX placement 1 ACTIVE · Drums'&&document.querySelector('#native-input-0-fx-1-state')?.textContent==='BYPASSED'&&document.querySelector('#native-input-0-fx-1-state')?.getAttribute('aria-label')==='Input 0 FX placement 2 BYPASSED'&&document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 1 Q: Drums')&&!document.getElementById('native-input-fx-scope-active-count')?.title.includes('FX 2')&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title&&document.getElementById('native-input-fx-scope-active-count')?.getAttribute('aria-label')===document.getElementById('native-input-fx-scope-active-count')?.title`,'chain-only preset recall keeps matched stored preset and updates new placement header, tooltip and accessible names');
  // Keyboard focus survives chain-order and preset-recall panel rebuilds.
  const setChain=async order=>{
   assert((await request({operation:'mixer',action:'chain',inputId:0,order})).ok,'focus focus-chain setup '+order);
   await wait(`document.getElementById('native-input-fx-chain').value===${JSON.stringify(order)}&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===${order.length}`,'focus rebuild layout '+order);
  };
  await setChain('QCDT');
  await wait(`document.querySelector('#native-input-0-fx-0-eqP1Gain')?.disabled===false`,'EQ focus target ready');
  assert.equal(await evaluate(`(()=>{const control=document.querySelector('#native-input-0-fx-0-eqP1Gain');control.focus();return document.activeElement===control;})()`),true,'precondition: focused placement slider');
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'TQCD'})).ok,'chain reorder moving EQ placement');
  await wait(`document.getElementById('native-input-fx-chain').value==='TQCD'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===4`,'moved-focus rebuild layout');
  const movedFocus=await evaluate(`(()=>{const active=document.activeElement,expected=document.querySelector('#native-input-0-fx-1-eqP1Gain');return {focused:active===expected,activeId:active?.id||'',expectedId:expected?.id||'',oldDetached:document.querySelector('#native-input-0-fx-0-eqP1Gain')===null};})()`);
  assert(movedFocus.focused&&movedFocus.expectedId==='native-input-0-fx-1-eqP1Gain'&&movedFocus.oldDetached,'focus follows the surviving reordered effect to its new slot: '+JSON.stringify(movedFocus));
  await setChain('QCDT');
  await wait(`document.querySelector('#native-input-0-fx-0-eqP1Gain')?.disabled===false`,'same-slot EQ focus target ready');
  await evaluate(`(()=>{window.__oldFocusControl=document.querySelector('#native-input-0-fx-0-eqP1Gain');window.__oldFocusControl.focus();})()`);
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QCTD'})).ok,'chain reorder keeping slot 0 EQ');
  await wait(`document.getElementById('native-input-fx-chain').value==='QCTD'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===4`,'same-slot-focus rebuild layout');
  const sameSlotFocus=await evaluate(`(()=>{const active=document.activeElement,current=document.querySelector('#native-input-0-fx-0-eqP1Gain');return {focused:active===current,replaced:current!==window.__oldFocusControl,oldConnected:!!window.__oldFocusControl?.isConnected,oldActive:active===window.__oldFocusControl};})()`);
  assert(sameSlotFocus.focused&&sameSlotFocus.replaced&&!sameSlotFocus.oldConnected&&!sameSlotFocus.oldActive,'focus restored to the rebuilt equivalent control and never a detached node: '+JSON.stringify(sameSlotFocus));
  await evaluate(`(()=>{window.__presetFocusOld=document.querySelector('#native-input-0-fx-0-eqP1Gain');window.__presetFocusOld.focus();})()`);
  assert((await request({operation:'mixer',action:'applyPreset',inputId:0,presetId:visibilityPreset})).ok,'full preset recall rebuilding placement layout');
  await wait(`document.getElementById('native-input-fx-chain').value==='QQ'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===2`,'preset-focus rebuild layout');
  const presetFocus=await evaluate(`(()=>{const active=document.activeElement,current=document.querySelector('#native-input-0-fx-0-eqP1Gain');return {focused:active===current,replaced:current!==window.__presetFocusOld,oldConnected:!!window.__presetFocusOld?.isConnected,oldActive:active===window.__presetFocusOld};})()`);
  assert(presetFocus.focused&&presetFocus.replaced&&!presetFocus.oldConnected&&!presetFocus.oldActive,'preset recall restores focus to the equivalent rebuilt placement control: '+JSON.stringify(presetFocus));
  await setChain('QCDT');
  await wait(`document.querySelector('#native-input-0-fx-3-distortionAmount')?.disabled===false`,'removed placement focus target ready');
  await evaluate(`(()=>{window.__removedFocusControl=document.querySelector('#native-input-0-fx-3-distortionAmount');window.__removedFocusControl.focus();})()`);
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QCD'})).ok,'chain removing focused drive placement');
  await wait(`document.getElementById('native-input-fx-chain').value==='QCD'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===3`,'removed-focus rebuild layout');
  const removedFocus=await evaluate(`(()=>{const active=document.activeElement,chain=document.getElementById('native-input-fx-chain');return {chainFocused:active===chain,activeId:active?.id||'',oldConnected:!!window.__removedFocusControl?.isConnected,oldActive:active===window.__removedFocusControl};})()`);
  assert(removedFocus.chainFocused&&!removedFocus.oldConnected&&!removedFocus.oldActive,'removed focused placement falls back to the chain field, never a detached element: '+JSON.stringify(removedFocus));
  await evaluate(`(()=>{delete window.__oldFocusControl;delete window.__presetFocusOld;delete window.__removedFocusControl;document.activeElement?.blur?.();})()`);
  // Loop-track effect placement focus: same descriptor/fallback behavior on
  // actual DOM nodes across chain reorder, preset recall and removal.
  await evaluate(`document.querySelectorAll('.main-tab-btn')[0]?.click()`);
  await wait(`document.getElementById('ws-loops')?.classList.contains('active')&&!!document.getElementById('loop-19-compressor')&&document.getElementById('loop-19-compressor').getBoundingClientRect().height>0`,'Loop Tracks workspace visible for focus restoration');
  {
   const loopTrack=19;
   const loopOrder=()=>evaluate(`[...document.querySelector('#loop-fx-container-${loopTrack}').children].map(span=>span.querySelector('input').id.split('-').at(-1))`);
   const waitLoopOrder=async expected=>{
    let got=[];
    for(let n=0;n<140;++n){got=await loopOrder();if(JSON.stringify(got)===JSON.stringify(expected))return;await delay(50);}
    assert.fail('loop FX toggle order '+JSON.stringify({expected,got}));
   };
   const setLoopChain=async(order,label)=>{
    assert((await request({operation:'signalChain',action:'set',track:loopTrack,order,expiresAt:Date.now()+3000})).ok,label);
   };
   const beforeLoopFocus=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const originalChain=beforeLoopFocus.tracks[loopTrack].signalChain;
   const initialOrder=await loopOrder();
   try{
    await setLoopChain('CQ','loop chain focus setup CQ');
    await waitLoopOrder(['reverse','compressor','eq']);
    await wait(`!document.getElementById('loop-${loopTrack}-compressor')?.disabled`,'loop compressor toggle enabled');
    assert.equal(await evaluate(`(()=>{const c=document.getElementById('loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__loopFocusOld=c;window.__loopScrollY=window.scrollY;return document.activeElement===c;})()`),true,'precondition: focused loop effect placement');
    await setLoopChain('QC','loop chain reorder QC');
    await waitLoopOrder(['reverse','eq','compressor']);
    const reordered=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('loop-${loopTrack}-compressor');return {focused:active===current,connected:!!current?.isConnected,same:current===window.__loopFocusOld,sameScroll:window.scrollY===window.__loopScrollY,activeId:active?.id||''};})()`);
    assert(reordered.focused&&reordered.connected&&reordered.same&&reordered.sameScroll&&reordered.activeId===`loop-${loopTrack}-compressor`,'loop chain reorder restores keyboard focus to the surviving placement control without scrolling: '+JSON.stringify(reordered));
    await setLoopChain('CQ','loop chain preset focus setup CQ');
    await waitLoopOrder(['reverse','compressor','eq']);
    assert(await evaluate(`(()=>{const c=document.getElementById('loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__loopPresetOld=c;window.__loopPresetScrollY=window.scrollY;return document.activeElement===c;})()`),'precondition: focused loop placement before preset recall');
    assert((await request({operation:'signalChain',action:'preset',track:loopTrack,preset:'Master Glue',expiresAt:Date.now()+3000})).ok,'loop preset recall Master Glue');
    await waitLoopOrder(['reverse','eq','compressor','griz']);
    const recalled=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('loop-${loopTrack}-compressor');return {focused:active===current,connected:!!current?.isConnected,same:current===window.__loopPresetOld,sameScroll:window.scrollY===window.__loopPresetScrollY,activeId:active?.id||''};})()`);
    assert(recalled.focused&&recalled.connected&&recalled.same&&recalled.sameScroll&&recalled.activeId===`loop-${loopTrack}-compressor`,'loop preset recall restores keyboard focus to the surviving placement control without scrolling: '+JSON.stringify(recalled));
    assert(await evaluate(`(()=>{const c=document.getElementById('loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__loopRemovedOld=c;window.__loopRemovedScrollY=window.scrollY;return document.activeElement===c;})()`),'precondition: focused loop placement before removal');
    await setLoopChain('Q','loop chain removing focused placement');
    await waitLoopOrder(['reverse','eq']);
    const removed=await evaluate(`(()=>{const active=document.activeElement,field=document.querySelector('#loop-${loopTrack} [aria-label="Loop FX Chain"]');return {chainFocused:active===field,sameScroll:window.scrollY===window.__loopRemovedScrollY,activeId:active?.id||'',oldConnected:!!window.__loopRemovedOld?.isConnected,oldActive:active===window.__loopRemovedOld};})()`);
    assert(removed.chainFocused&&removed.sameScroll&&!removed.oldConnected&&!removed.oldActive,'removed focused loop placement falls back to the loop FX chain field without scrolling, never a detached node: '+JSON.stringify(removed));
    // Dual main+LIVE snapshot update for the same track: one chain mutation
    // rebuilds both card placement groups; only the owning card may restore
    // focus to its surviving placement, without scrolling or chain fallback.
    const dualOrders=async()=>evaluate(`(()=>{const read=id=>[...document.querySelector('#'+id).children].map(span=>span.querySelector('input').id.split('-').at(-1));return {main:read('loop-fx-container-${loopTrack}'),live:read('live-loop-fx-container-${loopTrack}')};})()`);
    const waitDualOrders=async expected=>{
     let got;
     for(let n=0;n<140;++n){got=await dualOrders();if(JSON.stringify(got.main)===JSON.stringify(expected)&&JSON.stringify(got.live)===JSON.stringify(expected))return got;await delay(50);}
     assert.fail('dual main+LIVE loop FX order '+JSON.stringify({expected,got}));
    };
    const installFocusAudit=async()=>evaluate(`(()=>{if(!window.__dualFocusRestore){const original=HTMLElement.prototype.focus;window.__dualFocusRestore=()=>{HTMLElement.prototype.focus=original;};HTMLElement.prototype.focus=function(options){(window.__dualFocusCalls||(window.__dualFocusCalls=[])).push({id:this.id||'',aria:this.getAttribute?.('aria-label')||'',card:this.closest?.('.loop')?.id||'',preventScroll:!!(options&&options.preventScroll)});return original.call(this,options);};}window.__dualFocusCalls=[];return true;})()`);
    try{
     await setLoopChain('CQ','dual main+LIVE focus setup CQ');
     await waitDualOrders(['reverse','compressor','eq']);
     await wait(`!document.getElementById('loop-${loopTrack}-compressor')?.disabled&&!document.getElementById('live-loop-${loopTrack}-compressor')?.disabled`,'dual main/LIVE placement controls enabled');
     await installFocusAudit();
     assert.equal(await evaluate(`(()=>{const c=document.getElementById('loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__dualScrollY=window.scrollY;return document.activeElement===c;})()`),true,'precondition: focused main card placement before dual rebuild');
     await setLoopChain('QC','dual main+LIVE reorder QC');
     await waitDualOrders(['reverse','eq','compressor']);
     const mainOwned=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('loop-${loopTrack}-compressor'),live=document.getElementById('live-loop-${loopTrack}');return {focused:active===current,connected:!!current?.isConnected,sameScroll:window.scrollY===window.__dualScrollY,activeId:active?.id||'',nonOwningFocused:!!active&&live?.contains(active),calls:window.__dualFocusCalls.slice()};})()`);
     assert(mainOwned.focused&&mainOwned.connected&&mainOwned.sameScroll&&mainOwned.activeId===`loop-${loopTrack}-compressor`&&!mainOwned.nonOwningFocused,'dual main+LIVE rebuild restores main placement focus without scrolling or landing on LIVE/non-owning chain controls: '+JSON.stringify(mainOwned));
     assert(mainOwned.calls.some(call=>call.id===`loop-${loopTrack}-compressor`&&call.card===`loop-${loopTrack}`&&call.preventScroll)&&!mainOwned.calls.some(call=>call.card===`live-loop-${loopTrack}`||call.aria==='Apply FX Preset'||call.aria==='Loop FX Chain'),'main card restores its surviving placement with preventScroll and never focuses the non-owning LIVE card chain summary: '+JSON.stringify(mainOwned.calls));
     // Symmetric LIVE-owned focus while both groups rebuild from one update.
     await evaluate(`document.querySelectorAll('.main-tab-btn')[3].click()`);
     await wait(`document.getElementById('ws-live')?.classList.contains('active')&&!!document.getElementById('live-loop-${loopTrack}-compressor')&&!document.getElementById('live-loop-${loopTrack}-compressor')?.disabled`,'LIVE card placement visible and enabled');
     await installFocusAudit();
     assert.equal(await evaluate(`(()=>{const c=document.getElementById('live-loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__dualScrollY=window.scrollY;return document.activeElement===c;})()`),true,'precondition: focused LIVE card placement before dual rebuild');
     await setLoopChain('CQ','dual main+LIVE reorder back CQ');
     await waitDualOrders(['reverse','compressor','eq']);
     const liveOwned=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('live-loop-${loopTrack}-compressor'),live=document.getElementById('live-loop-${loopTrack}'),main=document.getElementById('loop-${loopTrack}');return {focused:active===current,connected:!!current?.isConnected,sameScroll:window.scrollY===window.__dualScrollY,activeId:active?.id||'',nonOwningFocused:!!active&&(main?.contains(active)||active===live?.querySelector('select[aria-label="Apply FX Preset"]')),calls:window.__dualFocusCalls.slice()};})()`);
     assert(liveOwned.focused&&liveOwned.connected&&liveOwned.sameScroll&&liveOwned.activeId===`live-loop-${loopTrack}-compressor`&&!liveOwned.nonOwningFocused,'dual main+LIVE rebuild restores LIVE placement focus without scrolling or landing on main/non-owning chain controls: '+JSON.stringify(liveOwned));
     assert(liveOwned.calls.some(call=>call.id===`live-loop-${loopTrack}-compressor`&&call.card===`live-loop-${loopTrack}`&&call.preventScroll)&&!liveOwned.calls.some(call=>call.card===`loop-${loopTrack}`||call.aria==='Apply FX Preset'||call.aria==='Loop FX Chain'),'LIVE card restores its surviving placement with preventScroll and never focuses the non-owning main card chain field/summary: '+JSON.stringify(liveOwned.calls));
    }finally{
     await evaluate(`(()=>{window.__dualFocusRestore?.();delete window.__dualFocusRestore;delete window.__dualFocusCalls;delete window.__dualScrollY;document.querySelectorAll('.main-tab-btn')[0]?.click();})()`);
    }
    // Main/LIVE tab switches preserve the focused loop FX placement and scroll
    // position for the same track in both directions, including real clicks
    // where the tab button takes focus before the switch handler runs.
    try{
     await waitDualOrders(['reverse','compressor','eq']);
     const mainTab=0,liveTab=3;
     const clickTab=async index=>{
      const box=await evaluate(`(()=>{const b=document.querySelectorAll('.main-tab-btn')[${index}],r=b.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:!!b.disabled};})()`);
      assert(!box.disabled,'main tab button enabled');
      await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:box.x,y:box.y});
      await call('Input.dispatchMouseEvent',{type:'mousePressed',x:box.x,y:box.y,button:'left',clickCount:1});
      await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:box.x,y:box.y,button:'left',clickCount:1});
     };
     await clickTab(liveTab);
     await wait(`document.getElementById('ws-live')?.classList.contains('active')&&!!document.getElementById('live-loop-${loopTrack}-compressor')&&!document.getElementById('live-loop-${loopTrack}-compressor')?.disabled`,'LIVE tab switch fixture ready');
     assert.equal(await evaluate(`(()=>{const c=document.getElementById('live-loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__tabScrollY=window.scrollY;return document.activeElement===c;})()`),true,'precondition: focused LIVE placement before tab switch to main');
     await installFocusAudit();
     const liveBeforeSwitch=await evaluate(`window.scrollY`);
     await clickTab(mainTab);
     await wait(`document.getElementById('ws-loops')?.classList.contains('active')&&!document.getElementById('loop-${loopTrack}-compressor')?.disabled`,'main tab switch restored');
     const toMain=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('loop-${loopTrack}-compressor'),live=document.getElementById('live-loop-${loopTrack}');return {focused:active===current,connected:!!current?.isConnected,sameScroll:window.scrollY===window.__tabScrollY,activeId:active?.id||'',nonOwningFocused:!!active&&live?.contains(active),calls:window.__dualFocusCalls.slice()};})()`);
     assert(liveBeforeSwitch===await evaluate(`window.__tabScrollY`),'precondition: LIVE scroll position captured');
     assert(toMain.focused&&toMain.connected&&toMain.sameScroll&&toMain.activeId===`loop-${loopTrack}-compressor`&&!toMain.nonOwningFocused,'LIVE to main tab switch restores the same-track placement focus without scrolling or landing on LIVE/chain controls: '+JSON.stringify(toMain));
     assert(toMain.calls.some(call=>call.id===`loop-${loopTrack}-compressor`&&call.card===`loop-${loopTrack}`&&call.preventScroll)&&!toMain.calls.some(call=>call.card===`live-loop-${loopTrack}`||call.aria==='Apply FX Preset'||call.aria==='Loop FX Chain'),'main tab switch restores its surviving placement with preventScroll and never falls back to chain/LIVE controls: '+JSON.stringify(toMain.calls));
     const mainBeforeSwitch=await evaluate(`(()=>{const c=document.getElementById('loop-${loopTrack}-compressor');c.focus({preventScroll:true});window.__tabSwitchScrollY=window.scrollY;return window.scrollY;})()`);
     await installFocusAudit();
     await clickTab(liveTab);
     await wait(`document.getElementById('ws-live')?.classList.contains('active')&&!!document.getElementById('live-loop-${loopTrack}-compressor')&&!document.getElementById('live-loop-${loopTrack}-compressor')?.disabled`,'LIVE tab switch rebuilt placements');
     const toLive=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('live-loop-${loopTrack}-compressor'),main=document.getElementById('loop-${loopTrack}');return {focused:active===current,connected:!!current?.isConnected,sameScroll:window.scrollY===window.__tabSwitchScrollY,activeId:active?.id||'',nonOwningFocused:!!active&&(main?.contains(active)||active===document.querySelector('#live-loop-${loopTrack} select[aria-label="Apply FX Preset"]')),calls:window.__dualFocusCalls.slice()};})()`);
     assert(mainBeforeSwitch===await evaluate(`window.__tabSwitchScrollY`),'precondition: main scroll position captured before LIVE switch');
     assert(toLive.focused&&toLive.connected&&toLive.sameScroll&&toLive.activeId===`live-loop-${loopTrack}-compressor`&&!toLive.nonOwningFocused,'main to LIVE tab switch restores the same-track rebuilt placement focus without scrolling or landing on main/chain controls: '+JSON.stringify(toLive));
     assert(toLive.calls.some(call=>call.id===`live-loop-${loopTrack}-compressor`&&call.card===`live-loop-${loopTrack}`&&call.preventScroll)&&!toLive.calls.some(call=>call.card===`loop-${loopTrack}`||call.aria==='Apply FX Preset'||call.aria==='Loop FX Chain'),'LIVE tab switch restores its rebuilt placement with preventScroll and never falls back to chain/main controls: '+JSON.stringify(toLive.calls));
    }finally{
     await evaluate(`(()=>{window.__dualFocusRestore?.();delete window.__dualFocusRestore;delete window.__dualFocusCalls;delete window.__tabScrollY;delete window.__tabSwitchScrollY;})()`);
    }
    // Keyboard-only main/LIVE activation with Enter or Space on a focused tab
    // button preserves the same-track loop FX placement focus and scroll.
    try{
     const pressTab=async(index,key,code,vk)=>{
      assert.equal(await evaluate(`(()=>{const b=document.querySelectorAll('.main-tab-btn')[${index}];if(b.disabled)return false;b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused main tab button for '+key);
      await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk,text:key==='Enter'?'\r':' '});
      await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk});
     };
     await evaluate(`document.querySelectorAll('.main-tab-btn')[0]?.click()`);
     await wait(`document.getElementById('ws-loops')?.classList.contains('active')&&!!document.getElementById('loop-${loopTrack}-compressor')&&!document.getElementById('loop-${loopTrack}-compressor')?.disabled`,'keyboard tab main fixture ready');
     for(const tab of [
      {fromTab:0,toTab:3,key:'Enter',code:'Enter',vk:13,sourceId:'ws-loops',targetId:'ws-live',fromPrefix:'loop',toPrefix:'live-loop'},
      {fromTab:3,toTab:0,key:'Enter',code:'Enter',vk:13,sourceId:'ws-live',targetId:'ws-loops',fromPrefix:'live-loop',toPrefix:'loop'},
      {fromTab:0,toTab:3,key:' ',code:'Space',vk:32,sourceId:'ws-loops',targetId:'ws-live',fromPrefix:'loop',toPrefix:'live-loop'},
      {fromTab:3,toTab:0,key:' ',code:'Space',vk:32,sourceId:'ws-live',targetId:'ws-loops',fromPrefix:'live-loop',toPrefix:'loop'}
     ]){
      await wait(`document.getElementById('${tab.sourceId}')?.classList.contains('active')&&!!document.getElementById('${tab.fromPrefix}-${loopTrack}-compressor')&&!document.getElementById('${tab.fromPrefix}-${loopTrack}-compressor')?.disabled`,'keyboard tab source ready '+tab.key);
      assert.equal(await evaluate(`(()=>{const c=document.getElementById('${tab.fromPrefix}-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__keyboardScrollY=window.scrollY;return document.activeElement===c;})()`),true,'precondition: focused '+tab.fromPrefix+' placement before keyboard tab activation '+tab.key);
      const before=await evaluate(`window.scrollY`);
      assert(before===await evaluate(`window.__keyboardScrollY`),'precondition: keyboard tab scroll captured');
      await installFocusAudit();
      await pressTab(tab.toTab,tab.key,tab.code,tab.vk);
      await wait(`document.getElementById('${tab.targetId}')?.classList.contains('active')&&!!document.getElementById('${tab.toPrefix}-${loopTrack}-compressor')&&!document.getElementById('${tab.toPrefix}-${loopTrack}-compressor')?.disabled`,'keyboard tab target '+tab.toPrefix+' '+tab.key);
      const moved=await evaluate(`(()=>{const active=document.activeElement,current=document.getElementById('${tab.toPrefix}-${loopTrack}-compressor'),other=document.getElementById('${tab.fromPrefix}-${loopTrack}');return {focused:active===current,connected:!!current?.isConnected,sameScroll:window.scrollY===window.__keyboardScrollY,activeId:active?.id||'',nonOwningFocused:!!active&&other?.contains(active),calls:window.__dualFocusCalls.slice()};})()`);
      assert(moved.focused&&moved.connected&&moved.sameScroll&&moved.activeId===`${tab.toPrefix}-${loopTrack}-compressor`&&!moved.nonOwningFocused,'keyboard '+tab.key+' '+tab.fromPrefix+' to '+tab.toPrefix+' tab switch restores same-track placement focus without scrolling: '+JSON.stringify(moved));
      assert(moved.calls.some(call=>call.id===`${tab.toPrefix}-${loopTrack}-compressor`&&call.card===`${tab.toPrefix}-${loopTrack}`&&call.preventScroll)&&!moved.calls.some(call=>call.card===`${tab.fromPrefix}-${loopTrack}`||call.aria==='Apply FX Preset'||call.aria==='Loop FX Chain'),'keyboard '+tab.key+' '+tab.toPrefix+' switch restores its placement with preventScroll and never falls back: '+JSON.stringify(moved.calls));
     }
    }finally{
     await evaluate(`(()=>{window.__dualFocusRestore?.();delete window.__dualFocusRestore;delete window.__dualFocusCalls;delete window.__keyboardScrollY;})()`);
    }
    // Passing through DRONE/TRACKER clears stale placement focus and scroll so
    // returning to main does not restore the old placement or scroll position.
    try{
     const switchTab=async index=>{
      assert.equal(await evaluate(`(()=>{const b=document.querySelectorAll('.main-tab-btn')[${index}];if(b.disabled)return false;b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'pass-through tab button focused');
      await call('Input.dispatchKeyEvent',{type:'keyDown',key:'Enter',code:'Enter',windowsVirtualKeyCode:13,text:'\r'});
      await call('Input.dispatchKeyEvent',{type:'keyUp',key:'Enter',code:'Enter',windowsVirtualKeyCode:13});
     };
     await evaluate(`document.querySelectorAll('.main-tab-btn')[0]?.click()`);
     await wait(`document.getElementById('ws-loops')?.classList.contains('active')&&!!document.getElementById('loop-${loopTrack}-compressor')&&!document.getElementById('loop-${loopTrack}-compressor')?.disabled`,'stale pass-through main fixture ready');
     assert.equal(await evaluate(`(()=>{const c=document.getElementById('loop-${loopTrack}-compressor');c.scrollIntoView({behavior:'instant',block:'center'});c.focus();window.__stalePlacement=c;window.__staleScrollY=window.scrollY;return document.activeElement===c;})()`),true,'precondition: focused main placement before stale pass-through');
     assert(await evaluate(`window.__staleScrollY>0`),'precondition: stale placement scroll is nonzero');
     await switchTab(1);
     await wait(`document.getElementById('ws-drone')?.classList.contains('active')`,'DRONE tab active during stale pass-through');
     await evaluate(`window.scrollTo({left:0,top:0,behavior:'instant'})`);
     await switchTab(2);
     await wait(`document.getElementById('ws-tracker')?.classList.contains('active')`,'TRACKER tab active during stale pass-through');
     await evaluate(`window.scrollTo({left:0,top:0,behavior:'instant'})`);
     await switchTab(0);
     await wait(`document.getElementById('ws-loops')?.classList.contains('active')&&!document.getElementById('loop-${loopTrack}-compressor')?.disabled`,'return to main after stale pass-through');
     const stale=await evaluate(`(()=>{const active=document.activeElement;return {oldFocused:active===window.__stalePlacement,oldScroll:window.__staleScrollY,scrollY:window.scrollY,activeId:active?.id||'',activeTag:active?.tagName||''};})()`);
     assert(!stale.oldFocused&&stale.scrollY!==stale.oldScroll,'returning to main after DRONE/TRACKER does not restore stale placement focus or scroll: '+JSON.stringify(stale));
    }finally{
     await evaluate(`(()=>{delete window.__stalePlacement;delete window.__staleScrollY;document.querySelectorAll('.main-tab-btn')[0]?.click();})()`);
    }
   }finally{
    try{
     await setLoopChain(originalChain,'restore original loop chain');
     await waitLoopOrder(initialOrder);
    }finally{
     await evaluate(`(()=>{delete window.__loopFocusOld;delete window.__loopPresetOld;delete window.__loopRemovedOld;delete window.__loopScrollY;delete window.__loopPresetScrollY;delete window.__loopRemovedScrollY;document.activeElement?.blur?.();})()`);
    }
   }
  }
  // Focused tab buttons activate with Enter/Space instead of global STOP ALL,
  // while an ordinary focused control still routes Space to STOP ALL.
  try{
   const press=async(key,code,vk)=>{
    await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk,text:key==='Enter'?'\r':' '});
    await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk});
   };
   const beforeTabs=await evaluate(`AionNative.request({operation:'snapshot'})`);
   const assertNoTransport=async label=>{
    const s=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(s.lastRequestId,beforeTabs.lastRequestId,label+' dispatches no global STOP ALL/transport command');
   };
   await evaluate(`document.getElementById('native-manual-open').click()`);
   await wait(`document.body.classList.contains('aion-manual-page-open')&&document.getElementById('native-manual-page')?.getBoundingClientRect().height>0&&document.getElementById('manual-en')?.getBoundingClientRect().height>0`,'manual page open for tab activation');
   await evaluate(`document.querySelectorAll('.manual-tab-btn')[0].click()`);
   await wait(`document.getElementById('manual-en')?.classList.contains('active')`,'manual tab baseline active');
   assert.equal(await evaluate(`(()=>{const b=document.querySelectorAll('.manual-tab-btn')[1];b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Spanish manual tab');
   await press(' ','Space',32);
   await wait(`document.getElementById('manual-es')?.classList.contains('active')&&document.querySelectorAll('.manual-tab-btn')[1]?.classList.contains('active')`,'manual tab Space activation');
   await assertNoTransport('manual tab Space activation');
   assert.equal(await evaluate(`(()=>{const b=document.querySelectorAll('.manual-tab-btn')[2];b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Portuguese manual tab');
   await press('Enter','Enter',13);
   await wait(`document.getElementById('manual-pt')?.classList.contains('active')&&document.querySelectorAll('.manual-tab-btn')[2]?.classList.contains('active')`,'manual tab Enter activation');
   await assertNoTransport('manual tab Enter activation');
   await evaluate(`document.querySelectorAll('.manual-tab-btn')[0].click()`);
   await wait(`document.getElementById('manual-en')?.classList.contains('active')`,'manual tab restored');
   await evaluate(`document.getElementById('native-manual-back').click()`);
   await wait(`!document.body.classList.contains('aion-manual-page-open')&&document.getElementById('native-manual-page')?.hidden&&document.getElementById('main')?.getBoundingClientRect().height>0&&document.getElementById('ws-loops')?.getBoundingClientRect().height>0`,'manual page returns to prior view');
   const loopFxTab=index=>`document.querySelectorAll('#fx-tabs-container > .tab-btn:not(.fx-input-tab)')[${index}]`;
   await evaluate(`${loopFxTab(0)}?.click()`);
   await wait(`${loopFxTab(0)}?.classList.contains('active')`,'Effects Controls loop tab baseline active');
   assert.equal(await evaluate(`(()=>{const b=${loopFxTab(1)};if(!b)return false;b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Loop 2 FX tab');
   await press(' ','Space',32);
   await wait(`${loopFxTab(1)}?.classList.contains('active')`,'Effects Controls loop tab Space activation');
   await assertNoTransport('Effects Controls loop tab Space activation');
   assert.equal(await evaluate(`(()=>{const b=document.getElementById('native-fx-tab-input-0');if(!b)return false;b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused INPUT 0 FX tab');
   await press(' ','Space',32);
   await wait(`document.getElementById('native-fx-tab-input-0')?.classList.contains('active')&&document.getElementById('native-input-fx-panel')?.getBoundingClientRect().height>0`,'Effects Controls input tab Space activation');
   await assertNoTransport('Effects Controls input tab Space activation');
   assert.equal(await evaluate(`(()=>{const b=${loopFxTab(0)};b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Loop 1 FX tab');
   await press(' ','Space',32);
   await wait(`${loopFxTab(0)}?.classList.contains('active')&&document.getElementById('native-input-fx-panel')?.getBoundingClientRect().height===0`,'Effects Controls loop tab restores track scope');
   await assertNoTransport('Effects Controls loop tab restore');
   await evaluate(`document.querySelector('#keyMappingUI .tab-btn[data-tab="midi"]')?.click()`);
   await wait(`document.getElementById('tab-midi')?.classList.contains('active')`,'mapping tab baseline active');
   assert.equal(await evaluate(`(()=>{const b=document.querySelector('#keyMappingUI .tab-btn[data-tab="kbd"]');if(!b)return false;b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused Keyboard mapping tab');
   await press(' ','Space',32);
   await wait(`document.getElementById('tab-kbd')?.classList.contains('active')&&document.querySelector('#keyMappingUI .tab-btn[data-tab="kbd"]')?.classList.contains('active')`,'mapping tab Space activation');
   await assertNoTransport('mapping tab Space activation');
   await evaluate(`document.querySelector('#keyMappingUI .tab-btn[data-tab="midi"]')?.click()`);
   await wait(`document.getElementById('tab-midi')?.classList.contains('active')`,'mapping tab restored');
   assert.equal(await evaluate(`(()=>{const b=document.createElement('button');b.id='native-nontab-space-probe';b.textContent='Non-tab probe';document.body.append(b);b.focus({preventScroll:true});return document.activeElement===b;})()`),true,'precondition: focused non-tab control');
   const beforeStop=await evaluate(`AionNative.request({operation:'snapshot'})`);
   await press(' ','Space',32);
   let afterStop=null;
   for(let n=0;n<80;++n){afterStop=await evaluate(`AionNative.request({operation:'snapshot'})`);if(afterStop.lastRequestId>beforeStop.lastRequestId)break;await delay(50);}
   assert.equal(afterStop.lastRequestId,beforeStop.lastRequestId+1,'non-tab focused control routes Space to exactly one STOP ALL command');
   assert(!afterStop.rejected,'non-tab Space STOP ALL is accepted by the audio owner');
  }finally{
   await evaluate(`document.getElementById('native-nontab-space-probe')?.remove();document.activeElement?.blur?.();`);
  }
  // INPUT 0 ZigZ placement: the shared regular zigZ panel is provisioned for an
  // input slot and edits through the same native placement path as loop tracks.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'Z'})).ok,'input ZigZ chain setup');
  await wait(`document.getElementById('native-input-fx-chain').value==='Z'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===1`,'input ZigZ chain layout');
  await evaluate(`document.querySelectorAll('.main-tab-btn')[0]?.click();document.getElementById('native-fx-tab-input-0')?.click();`);
  await wait(`document.getElementById('native-fx-tab-input-0')?.classList.contains('active')&&document.getElementById('native-input-fx-panel')?.getBoundingClientRect().height>0`,'input FX scope active for ZigZ');
  const zigzLayout=await evaluate(`(()=>{
   const panel=document.querySelector('#native-input-0-fx-0-native-zigz-panel');
   const wrapper=panel?.closest('.input-fx-placement');
   const toggle=document.querySelector('#native-input-fx-links input[data-backend="native:zigZ"]');
   const link=document.querySelector('#native-input-fx-links button[data-backend="native:zigZ"]');
   return {
    panelId:panel?.id??'',effectKey:panel?.dataset.effectKey??'',scope:panel?.dataset.fxScope??'',inputId:panel?.dataset.inputId??'',inputSlot:panel?.dataset.inputSlot??'',
    header:wrapper?.querySelector('.input-fx-placement-header > span')?.textContent??'',wrapperLabel:wrapper?.getAttribute('aria-label')??'',title:document.getElementById('native-input-0-fx-0-native-zigz-title')?.textContent??'',
    enabledLabel:document.getElementById('native-input-0-fx-0-native-zigz-enabled')?.getAttribute('aria-label')??'',presetLabel:document.getElementById('native-input-0-fx-0-sel_zigz')?.getAttribute('aria-label')??'',
    linkText:link?.textContent??'',placed:toggle?.dataset.placed??'',slot:toggle?.dataset.slot??'',checked:!!toggle?.checked,linkPlaced:link?.dataset.placed??'',linkSlot:link?.dataset.slot??'',linkEnabled:!link?.disabled,
    toggleLabel:toggle?.getAttribute('aria-label')??''};})()`);
  assert.equal(zigzLayout.panelId,'native-input-0-fx-0-native-zigz-panel','ZigZ placement mounts the shared zigZ module with its placement ID');
  assert.equal(zigzLayout.effectKey,'zigZ','ZigZ module keeps the shared effect key');
  assert.equal(zigzLayout.scope,'input','ZigZ module reports the input FX scope');
  assert.deepEqual([zigzLayout.inputId,zigzLayout.inputSlot],['0','0'],'ZigZ module carries the explicit input ID and slot');
  assert.equal(zigzLayout.header,'FX 1 · ZigZ (Z)','ZigZ placement header keeps the regular effect name/letter');
  assert.equal(zigzLayout.wrapperLabel,'Input 0 FX placement 1 ZigZ (Z)','ZigZ placement section has its accessible name');
  assert.equal(zigzLayout.title,'Input 0 · FX 1 — ZIGZ PAN (Z)','ZigZ panel title names the input placement');
  assert.equal(zigzLayout.enabledLabel,'Input 0 FX placement 1 ZigZ enabled','ZigZ enabled checkbox has a placement-specific name');
  assert.equal(zigzLayout.presetLabel,'Input 0 FX placement 1 ZigZ preset','ZigZ preset selector has a placement-specific name');
  assert.equal(zigzLayout.linkText,'zigZ','canonical row keeps the regular zigZ hyperlink label');
  assert.deepEqual([zigzLayout.placed,zigzLayout.slot,zigzLayout.checked],['true','0',false],'fresh chain placement is bypassed with its row toggle present: '+JSON.stringify(zigzLayout));
  assert.deepEqual([zigzLayout.linkPlaced,zigzLayout.linkSlot,zigzLayout.linkEnabled],['true','0',true],'placed zigZ letter link is navigable: '+JSON.stringify(zigzLayout));
  // Enable it through the real panel control; the canonical row toggle follows.
  await evaluate(`(()=>{const e=document.querySelector('#native-input-0-fx-0-native-zigz-enabled');e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
  await wait(`document.querySelector('#native-input-fx-links input[data-backend="native:zigZ"]')?.checked===true&&(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0);return fx?.backend==='native:zigZ'&&fx.enabled;})()`,'input ZigZ placement enabled');
  assert.equal(await evaluate(`document.querySelector('#native-input-fx-links input[data-backend="native:zigZ"]')?.getAttribute('aria-label')`),'Input ZigZ placement 1 enabled','row toggle reflects the accepted native placement');
  // Letter link reveals the shared regular panel below the pinned header.
  await evaluate(`document.querySelector('#native-input-fx-links button[data-backend="native:zigZ"]').click()`);
  await wait(`(()=>{const w=document.querySelector('.input-fx-placement[data-input-slot="0"]'),sticky=document.querySelector('.sticky-top');if(!w)return false;const r=w.getBoundingClientRect(),s=sticky.getBoundingClientRect();return r.top>=s.bottom-2&&r.top<innerHeight;})()`,'ZigZ letter link reveals shared panel below sticky header');
  // A real slider edit lands on this placement and clears its stored preset.
  await wait(`document.querySelector('#native-input-0-fx-0-zigZDepth')?.disabled===false`,'input ZigZ slider ready');
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-0-zigZDepth');c.focus();c.value='0.35';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0);return fx?.backend==='native:zigZ'&&Math.abs((fx.parameters?.depth??-1)-0.35)<1e-9&&fx.preset==='';})()`,'input ZigZ manual depth edit');
  // A real preset selection applies the native ZigZ preset to the same placement.
  await edit('#native-input-0-fx-0-sel_zigz','slow-pan');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0);return fx?.preset==='slow-pan'&&Math.abs((fx.parameters?.rate??-1)-0.5)<1e-9&&Math.abs((fx.parameters?.depth??-1)-0.8)<1e-9&&Math.abs(fx.parameters?.phase??-1)<1e-9;})()`,'input ZigZ preset apply');
  const zigzState=(await evaluate(`AionNative.request({operation:'snapshot'})`)).mixer.inputs[0].fxSlots.find(fx=>fx.slot===0);
  assert.equal(zigzState.backend,'native:zigZ','ZigZ placement keeps its native backend identity');
  assert.equal(zigzState.enabled,true,'ZigZ placement keeps its enabled state');
  assert.equal(zigzState.preset,'slow-pan','ZigZ preset selection is stored natively: '+JSON.stringify(zigzState));
  assert(Math.abs(zigzState.parameters.rate-0.5)<1e-9&&Math.abs(zigzState.parameters.depth-0.8)<1e-9&&Math.abs(zigzState.parameters.phase)<1e-9,'ZigZ preset values are stored natively: '+JSON.stringify(zigzState.parameters));
  // INPUT 0 Griz placement: the shared regular Griz controls drive the same
  // native placement path as loop tracks; no input-only widget catalog exists.
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'G'})).ok,'input Griz chain setup');
  await wait(`document.getElementById('native-input-fx-chain').value==='G'&&document.querySelectorAll('#native-input-fx-panels .input-fx-placement').length===1`,'input Griz chain layout');
  await evaluate(`document.querySelectorAll('.main-tab-btn')[0]?.click();document.getElementById('native-fx-tab-input-0')?.click();`);
  await wait(`document.getElementById('native-fx-tab-input-0')?.classList.contains('active')&&document.getElementById('native-input-fx-panel')?.getBoundingClientRect().height>0`,'input FX scope active for Griz');
  const grizLayout=await evaluate(`(()=>{
   const panel=document.querySelector('#native-input-0-fx-0-native-griz-panel');
   const wrapper=panel?.closest('.input-fx-placement');
   const toggle=document.querySelector('#native-input-fx-links input[data-backend="native:griz"]');
   const link=document.querySelector('#native-input-fx-links button[data-backend="native:griz"]');
   return {
    panelId:panel?.id??'',effectKey:panel?.dataset.effectKey??'',scope:panel?.dataset.fxScope??'',inputId:panel?.dataset.inputId??'',inputSlot:panel?.dataset.inputSlot??'',
    header:wrapper?.querySelector('.input-fx-placement-header > span')?.textContent??'',wrapperLabel:wrapper?.getAttribute('aria-label')??'',title:document.getElementById('native-input-0-fx-0-native-griz-title')?.textContent??'',
    enabledLabel:document.getElementById('native-input-0-fx-0-native-griz-enabled')?.getAttribute('aria-label')??'',presetLabel:document.getElementById('native-input-0-fx-0-sel_griz')?.getAttribute('aria-label')??'',
    linkText:link?.textContent??'',placed:toggle?.dataset.placed??'',slot:toggle?.dataset.slot??'',checked:!!toggle?.checked,linkPlaced:link?.dataset.placed??'',linkSlot:link?.dataset.slot??'',linkEnabled:!link?.disabled};})()`);
  assert.equal(grizLayout.panelId,'native-input-0-fx-0-native-griz-panel','Griz placement mounts the shared Griz module with its placement ID');
  assert.equal(grizLayout.effectKey,'griz','Griz module keeps the shared effect key');
  assert.equal(grizLayout.scope,'input','Griz module reports the input FX scope');
  assert.deepEqual([grizLayout.inputId,grizLayout.inputSlot],['0','0'],'Griz module carries the explicit input ID and slot');
  assert.equal(grizLayout.header,'FX 1 · Griz (G)','Griz placement header keeps the regular effect name/letter');
  assert.equal(grizLayout.wrapperLabel,'Input 0 FX placement 1 Griz (G)','Griz placement section has its accessible name');
  assert.equal(grizLayout.title,'Input 0 · FX 1 — GRIZ (G)','Griz panel title names the input placement');
  assert.equal(grizLayout.enabledLabel,'Input 0 FX placement 1 Griz enabled','Griz enabled checkbox has a placement-specific name');
  assert.equal(grizLayout.presetLabel,'Input 0 FX placement 1 Griz preset','Griz preset selector has a placement-specific name');
  assert.equal(grizLayout.linkText,'Griz','canonical row keeps the regular Griz hyperlink label');
  assert.deepEqual([grizLayout.placed,grizLayout.slot,grizLayout.checked],['true','0',false],'fresh Griz chain placement is bypassed with its row toggle present: '+JSON.stringify(grizLayout));
  assert.deepEqual([grizLayout.linkPlaced,grizLayout.linkSlot,grizLayout.linkEnabled],['true','0',true],'placed Griz letter link is navigable: '+JSON.stringify(grizLayout));
  // Enable it through the real panel control; the canonical row toggle follows.
  await evaluate(`(()=>{const e=document.querySelector('#native-input-0-fx-0-native-griz-enabled');e.checked=true;e.dispatchEvent(new Event('change',{bubbles:true}));})()`);
  await wait(`document.querySelector('#native-input-fx-links input[data-backend="native:griz"]')?.checked===true&&(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0);return fx?.backend==='native:griz'&&fx.enabled;})()`,'input Griz placement enabled');
  // A real slider edit lands on this placement and clears its stored preset.
  await wait(`document.querySelector('#native-input-0-fx-0-grizDepth')?.disabled===false`,'input Griz slider ready');
  await evaluate(`(()=>{const c=document.querySelector('#native-input-0-fx-0-grizDepth');c.focus();c.value='0.35';c.dispatchEvent(new Event('input',{bubbles:true}));})()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0);return fx?.backend==='native:griz'&&Math.abs((fx.parameters?.depth??-1)-0.35)<1e-9&&fx.preset==='';})()`,'input Griz manual depth edit');
  // A real preset selection applies the native Griz preset to the same placement.
  await edit('#native-input-0-fx-0-sel_griz','slow-grind');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===0);return fx?.preset==='slow-grind'&&Math.abs((fx.parameters?.rate??-1)-0.5)<1e-9&&Math.abs((fx.parameters?.wave??-1)-3)<1e-9;})()`,'input Griz preset apply');
  const grizState=(await evaluate(`AionNative.request({operation:'snapshot'})`)).mixer.inputs[0].fxSlots.find(fx=>fx.slot===0);
  assert.equal(grizState.backend,'native:griz','Griz placement keeps its native backend identity');
  assert.equal(grizState.enabled,true,'Griz placement keeps its enabled state');
  assert.equal(grizState.preset,'slow-grind','Griz preset selection is stored natively: '+JSON.stringify(grizState));
 }catch(error){
  try{console.error('Layout failure state',JSON.stringify(await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {chain:document.getElementById('native-input-fx-chain')?.value,links:document.getElementById('native-input-fx-chain').value,status:document.getElementById('native-status')?.textContent,mixer:s.mixer};})()`)));}catch{}
  throw error;
 }finally{
  try{
   if(temporaryPreset)assert((await request({operation:'mixer',action:'deletePreset',inputId:0,presetId:temporaryPreset})).ok,'temporary input preset cleanup');
   if(bypassPreset)assert((await request({operation:'mixer',action:'deletePreset',inputId:0,presetId:bypassPreset})).ok,'temporary bypass preset cleanup');
   if(visibilityPreset)assert((await request({operation:'mixer',action:'deletePreset',inputId:0,presetId:visibilityPreset})).ok,'preset visibility fixture cleanup');
   if(original){
    for(let slot=0;slot<11;slot++){
     const fx=original.mixer.inputs[0].fxSlots.find(fx=>fx.slot===slot);
     let restore={backend:'empty'};
     if(fx){
      restore={backend:fx.backend,enabled:fx.enabled};
      if(fx.preset)restore.preset=fx.preset;
      else if(fx.parameters&&fx.backend!=='empty')restore.parameters=fx.parameters;
     }
     assert((await request({operation:'mixer',action:'fx',inputId:0,slot,...restore})).ok,'original effect placement restored');
    }
    assert((await request({operation:'mixer',action:'chain',inputId:0,order:original.hostedEffectChain?.order||''})).ok,'original input chain order restored');
    const restored=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.deepEqual(restored.mixer.inputs[0].fxSlots,original.mixer.inputs[0].fxSlots,'exact original effect values, bypass and preset identities restored');
   }
  }finally{ws.close();}
 }
 console.log('PASS actual WebView2: shared regular-effect input panels, letter navigation, interactive EQ canvas, duplicate placement isolation, strip chain/presets and exact cleanup');
})().catch(error=>{console.error(error);process.exitCode=1;});
