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
 let original,temporaryPreset;
 try{
  await wait(`!!document.getElementById('native-input-fx-chain')&&!!document.getElementById('native-input-fx-panels')`,'shared input FX mounted');
  await evaluate(`(()=>{document.querySelectorAll('.main-tab-btn')[0]?.click();document.getElementById('native-fx-tab-input-0')?.click();})()`);
  await wait(`document.getElementById('native-fx-tab-input-0')?.classList.contains('active')&&document.getElementById('native-input-fx-panel')?.getBoundingClientRect().height>0`,'input FX scope selected');
  original=await evaluate(`AionNative.request({operation:'snapshot'})`);
  const originalTrackFx=JSON.stringify(original.tracks.map(t=>({equalizer:t.equalizer,compressor:t.compressor,delay:t.delay,drives:t.drives,reverb:t.reverb,dusk:t.dusk})));
  assert((await request({operation:'mixer',action:'chain',inputId:0,order:'QCDT'})).ok);
  await wait(`[...document.querySelectorAll('#native-input-fx-links button')].map(e=>e.textContent).join('')==='QCDT'`,'letter links');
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
  await evaluate(`document.querySelectorAll('#native-input-fx-links button')[1].click()`);
  await wait(`(()=>{const w=document.querySelector('.input-fx-placement[data-input-slot="1"]'),sticky=document.querySelector('.sticky-top');if(!w)return false;const r=w.getBoundingClientRect(),s=sticky.getBoundingClientRect();return r.top>=s.bottom-2&&r.top<innerHeight;})()`,'letter link reveals shared panel below sticky header');
  // Rejected focused chain restores native order; chain-only preset preserves settings.
  await edit('#native-input-fx-chain','R');
  assert.equal(await evaluate(`document.getElementById('native-input-fx-chain').value`),'TTQ','focused rejected chain restores native order');
  const saved=await request({operation:'mixer',action:'savePreset',inputId:0,name:'shared-layout-'+Date.now()});
  assert(saved.ok);temporaryPreset=Number(saved.preset.id);
  await wait(`[...document.getElementById('native-input-fx-preset').options].some(o=>o.value==='${temporaryPreset}')`,'saved full preset option');
  await edit('#native-input-fx-chain','QTT');
  await wait(`[...document.querySelectorAll('#native-input-fx-links button')].map(e=>e.textContent).join('')==='QTT'`,'chain reorder QTT');
  await edit('#native-input-chain-preset','preset:'+temporaryPreset);
  await wait(`[...document.querySelectorAll('#native-input-fx-links button')].map(e=>e.textContent).join('')==='TTQ'`,'chain-only preset restores order');
  state=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(state.mixer.inputs[0].fxSlots.find(fx=>fx.slot===1).parameters.amount,64,'chain-only recall preserves current duplicate settings');
  const finalState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  assert.equal(JSON.stringify(finalState.tracks.map(t=>({equalizer:t.equalizer,compressor:t.compressor,delay:t.delay,drives:t.drives,reverb:t.reverb,dusk:t.dusk}))),originalTrackFx,'shared input panel edits leave loop track FX unchanged');
  const output=path.resolve(__dirname,'../build/input-ui-codex');fs.mkdirSync(output,{recursive:true});
  await evaluate(`(()=>{const e=document.getElementById('inputTracksContainer');e.style.scrollMarginTop=(Math.ceil(document.querySelector('.sticky-top').getBoundingClientRect().height)+16)+'px';e.scrollIntoView({behavior:'instant',block:'start'});})()`);await delay(200);
  let screenshot=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});fs.writeFileSync(path.join(output,'input-strip.png'),Buffer.from(screenshot.data,'base64'));
  await evaluate(`(()=>{const e=document.getElementById('native-input-fx-panel');e.style.scrollMarginTop=(Math.ceil(document.querySelector('.sticky-top').getBoundingClientRect().height)+16)+'px';e.scrollIntoView({behavior:'instant',block:'start'});})()`);await delay(200);
  screenshot=await call('Page.captureScreenshot',{format:'png',captureBeyondViewport:false});fs.writeFileSync(path.join(output,'input-effects.png'),Buffer.from(screenshot.data,'base64'));
 }catch(error){
  try{console.error('Layout failure state',JSON.stringify(await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return {chain:document.getElementById('native-input-fx-chain')?.value,links:[...document.querySelectorAll('#native-input-fx-links button')].map(e=>e.textContent).join(''),status:document.getElementById('native-status')?.textContent,mixer:s.mixer};})()`)));}catch{}
  throw error;
 }finally{
  try{
   if(temporaryPreset)assert((await request({operation:'mixer',action:'deletePreset',inputId:0,presetId:temporaryPreset})).ok,'temporary input preset cleanup');
   if(original){
    for(let slot=0;slot<4;slot++){
     const fx=original.mixer.inputs[0].fxSlots.find(fx=>fx.slot===slot);
     let restore={backend:'empty'};
     if(fx){
      restore={backend:fx.backend,enabled:fx.enabled};
      if(fx.preset)restore.preset=fx.preset;
      else if(fx.parameters&&fx.backend!=='empty')restore.parameters=fx.parameters;
     }
     assert((await request({operation:'mixer',action:'fx',inputId:0,slot,...restore})).ok,'original effect placement restored');
    }
    const restored=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.deepEqual(restored.mixer.inputs[0].fxSlots,original.mixer.inputs[0].fxSlots,'exact original effect values, bypass and preset identities restored');
   }
  }finally{ws.close();}
 }
 console.log('PASS actual WebView2: shared regular-effect input panels, letter navigation, interactive EQ canvas, duplicate placement isolation, strip chain/presets and exact cleanup');
})().catch(error=>{console.error(error);process.exitCode=1;});
