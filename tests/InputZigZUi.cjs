// SPDX-License-Identifier: AGPL-3.0-only
// INPUT 0 ZigZ end-to-end: real WebView2 controls, real Standalone engine,
// synthetic input, rendered master stereo PCM at the requested block size.
// Only Input 0 is monitored, at unity trim/fader/pan/monitor/master, so the
// performed INPUT 0 signal is what reaches the captured master output.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const wait=ms=>new Promise(r=>setTimeout(r,ms)),f32=Math.fround;
const block=Number(process.argv[2]||64);
assert(block===64||block===128,'Use 64/128 samples.');
const repo=path.resolve(__dirname,'..');
const runDir=path.join(repo,'build/windows/Release','wav-export-'+block);
const outDir=process.env.AION_INPUT_ZIGZ_OUT;
assert(outDir,'Use tools/TestInputZigZUi.ps1 with its owned host.');
fs.mkdirSync(outDir,{recursive:true});
const sampleRate=48000;
const captureFile=path.join(runDir,'output-capture.json'),captureBin=path.join(runDir,'output-capture.bin');
const captureStarted=path.join(runDir,'output-capture-started'),captureRejected=path.join(runDir,'output-capture-rejected.json');
// Frozen native source/core/ZigZSettings.h values. The UI must store exactly these.
const nativeZigZPresets={
 'default':[4,.7,0],'slow-pan':[.5,.8,0],'fast-chop':[.25,1,0],'offset-mid':[2,1,.5],
 'subtle-sway':[8,.3,0],'tremolo-pulse':[6,.9,0],'wide-drift':[.2,.6,.25]
};
let socket;const errors=[];
(async()=>{
 let target;
 for(let n=0;n<100;++n){try{target=(await(await fetch('http://127.0.0.1:9235/json')).json()).find(t=>t.url.includes('juce.backend'));}catch{}if(target)break;await wait(100);}
 assert(target,'WebView2 INPUT 0 page not found');
 socket=new WebSocket(target.webSocketDebuggerUrl);
 await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});
 let serial=0;const replies=new Map();
 socket.addEventListener('message',e=>{const r=JSON.parse(e.data);if(r.method==='Runtime.exceptionThrown')errors.push(r.params.exceptionDetails);replies.get(r.id)?.(r);});
 const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++serial,timer=setTimeout(()=>{replies.delete(id);reject(Error(method+' timeout'));},20000);replies.set(id,r=>{clearTimeout(timer);replies.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 const rpc=r=>evaluate('AionNative.request('+JSON.stringify(r)+')'),snapshot=()=>rpc({operation:'snapshot'});
 const until=async(predicate,label)=>{let s;for(let n=0;n<300;++n){s=await snapshot();if(predicate(s))return s;await wait(50);}assert.fail(label+': '+JSON.stringify(s?.mixer?.inputs?.[0]));};
 const waitDom=async(expression,label,attempts=200)=>{for(let n=0;n<attempts;++n){if(await evaluate(expression))return;await wait(50);}assert.fail('Timed out: '+label);};
 const edit=async(selector,value,event='change')=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing control '+${JSON.stringify(selector)});e.focus();e.value=${JSON.stringify(String(value))};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}));return e.value;})()`);
 const clickCheckbox=selector=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing checkbox');e.focus();e.click();return e.checked;})()`);
 const slot=(s,backend='native:zigZ')=>s?.mixer?.inputs?.[0]?.fxSlots?.find(fx=>fx.backend===backend)||null;
 const presetOptions=()=>evaluate(`[...document.querySelectorAll('#native-input-0-fx-0-sel_zigz option')].map(o=>o.value).filter(Boolean)`);
 await call('Page.enable');await call('Runtime.enable');
 let ready=false;
 for(let n=0;n<200;++n){ready=await evaluate('!!document.querySelector("#native-input-fx-chain")&&typeof window.AionNative?.request==="function"');if(ready)break;await wait(100);}
 assert(ready,'INPUT 0 editor initialized');await call('Emulation.setFocusEmulationEnabled',{enabled:true});
 await until(s=>s.audioReady&&s.inputAvailable,'audio active');
 for(const [id,value] of [['masterGain',1],['inputMonitor',1],['metronomeVolume',0],['syncMode',0],['autoPlayAfterRecord',0]])
  assert((await rpc({operation:'setParameter',id,value})).ok,id+' accepted');
 // Unity INPUT 0 strip and monitor level through the real controls.
 await edit('#native-input-trim','1','input');await edit('#native-input-fader','1','input');
 await edit('#native-input-pan','5','input');await edit('#native-monitor-level','1','input');
 // Mono-left makes the dry input identical on both channels, so ZigZ's
 // stereo pan width is a direct, phase-invariant measure of its depth.
 await edit('#native-input-source','mono-left');
 const unity=await until(s=>s.mixer.inputs[0].trim===1&&s.mixer.inputs[0].fader===1&&s.mixer.inputs[0].pan===5&&s.mixer.inputs[0].sourceMode==='mono-left'&&s.mixer.monitorLevel===1&&!s.mixer.inputs[0].mute,'unity input routing');
 assert.equal(unity.mixer.inputs[0].fxSlots.length,0,'INPUT 0 starts with an empty FX chain');
 await evaluate(`document.querySelectorAll('.main-tab-btn')[0].click()`);
 await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
 let captureSerial=1000+block;
 function readCapture(label){
  const meta=JSON.parse(fs.readFileSync(captureFile,'utf8'));
  assert.equal(meta.serial,readCapture.serial,label+' capture serial');
  assert.equal(meta.blockSize,block,label+' block size');
  assert(meta.frames>sampleRate/2,label+' captured enough frames: '+meta.frames);
  assert(!meta.discontinuous,label+' capture is continuous');
  const raw=fs.readFileSync(captureBin);
  assert.equal(raw.length,meta.frames*2*4,label+' byte count');
  return {label,startFrame:meta.startFrame,frames:meta.frames,generation:meta.generation,
   samples:new Float32Array(raw.buffer,raw.byteOffset,raw.byteLength/4)};
 }
 const writeWav=(label,cap)=>{
  const bytes=44+cap.frames*2*4,b=Buffer.alloc(bytes);
  b.write('RIFF',0);b.writeUInt32LE(bytes-8,4);b.write('WAVE',8);b.write('fmt ',12);
  b.writeUInt32LE(16,16);b.writeUInt16LE(3,20);b.writeUInt16LE(2,22);b.writeUInt32LE(sampleRate,24);
  b.writeUInt32LE(sampleRate*2*4,28);b.writeUInt16LE(2*4,32);b.writeUInt16LE(32,34);b.write('data',36);b.writeUInt32LE(cap.frames*2*4,40);
  for(let i=0;i<cap.frames*2;++i)b.writeFloatLE(cap.samples[i],44+i*4);
  fs.writeFileSync(path.join(outDir,`input0-master-${label}-${block}.wav`),b);
 };
 const capture=async label=>{
  for(const file of [captureFile,captureBin,captureStarted,captureRejected])fs.rmSync(file,{force:true});
  const serial=++captureSerial;readCapture.serial=serial;
  fs.writeFileSync(path.join(runDir,'output-capture-start'),String(serial),'utf8');
  let started;
  for(let n=0;n<300&&!started;++n){
   try{const rejected=JSON.parse(fs.readFileSync(captureRejected,'utf8'));assert.notEqual(rejected.serial,serial,'capture refused: '+JSON.stringify(rejected));}catch(e){if(e.code!=='ENOENT')throw e;}
   try{const candidate=fs.readFileSync(captureStarted,'utf8').trim().split(/\s+/).map(Number);if(candidate[1]===serial)started=candidate;}catch{}
   if(!started)await wait(20);
  }
  assert(started&&started[1]===serial,label+' capture started by the audio thread');
  await wait(900);
  fs.writeFileSync(path.join(runDir,'output-capture-stop'),'1','utf8');
  let meta;
  for(let n=0;n<500&&!meta;++n){try{const candidate=JSON.parse(fs.readFileSync(captureFile,'utf8'));if(candidate.serial===serial)meta=candidate;}catch{}if(!meta)await wait(20);}
  assert(meta,label+' capture published');
  const cap=readCapture(label);writeWav(label,cap);
  console.log(`CAPTURE ${label} ${block}: start=${cap.startFrame} frames=${cap.frames}`);
  return cap;
 };
 // The synthetic input repeats every 48000 frames, so captures taken at
 // different times are compared at the same input phase. Bypassed/master paths
 // are memoryless once settled, which makes that alignment exact.
 const compare=(a,b,label)=>{
  const byPhase=new Map();
  for(let i=0;i<a.frames;++i)byPhase.set((a.startFrame+i)%sampleRate,[a.samples[i*2],a.samples[i*2+1]]);
  let maxDiff=0,exact=true,peak=0,frames=0;
  for(let i=0;i<b.frames;++i){
   const peer=byPhase.get((b.startFrame+i)%sampleRate);if(!peer)continue;
   ++frames;
   for(let c=0;c<2;++c){
    const av=peer[c],bv=b.samples[i*2+c];
    peak=Math.max(peak,Math.abs(av));
    if(av!==bv){exact=false;maxDiff=Math.max(maxDiff,Math.abs(av-bv));}
   }
  }
  assert(frames>sampleRate/2,label+' phase-aligned overlap');
  return {label,frames,maxDiff,exact,peak};
 };
 const width=cap=>{let max=0,sum=0;for(let i=0;i<cap.frames;++i){const d=cap.samples[i*2]-cap.samples[i*2+1];max=Math.max(max,Math.abs(d));sum+=d*d;}return {max,rms:Math.sqrt(sum/Math.max(1,cap.frames))};};
 // Dry reference: no FX placement at all.
 const dry=await capture('dry');
 // Place Z through the real input chain field, then apply every frozen preset.
 await edit('#native-input-fx-chain','Z');
 const placed=await until(s=>slot(s)?.slot===0,'INPUT 0 ZigZ placement');
 assert(placed.mixer.inputs[0].fxSlots.length===1,'only Z is placed');
 await waitDom(`!!document.querySelector('#native-input-0-fx-0-sel_zigz')&&!!document.querySelector('#native-input-0-fx-0-zigZDepth')&&!!document.querySelector('#native-input-0-fx-0-native-zigz-enabled')`,'shared regular ZigZ panel rendered for INPUT 0');
 assert.equal(await evaluate(`document.querySelector('#native-input-fx-links input[data-backend="native:zigZ"]')?.dataset.placed`),'true','input row marks Z placed');
 assert.deepEqual(await presetOptions(),Object.keys(nativeZigZPresets),'seven native ZigZ preset names are presented');
 for(const [name,values] of Object.entries(nativeZigZPresets)){
  await edit('#native-input-0-fx-0-sel_zigz',name);
  const stored=await until(s=>slot(s)?.preset===name,`preset ${name} stored`);
  const actual=[stored.mixer.inputs[0].fxSlots[0].parameters.rate,stored.mixer.inputs[0].fxSlots[0].parameters.depth,stored.mixer.inputs[0].fxSlots[0].parameters.phase];
  assert.deepEqual(actual,values,`${name} matches native zigZPresetValues`);
 }
 await edit('#native-input-0-fx-0-sel_zigz','slow-pan');
 const slow=await until(s=>slot(s)?.preset==='slow-pan','slow-pan stored');
 assert.deepEqual([slow.mixer.inputs[0].fxSlots[0].parameters.rate,slow.mixer.inputs[0].fxSlots[0].parameters.depth,slow.mixer.inputs[0].fxSlots[0].parameters.phase],nativeZigZPresets['slow-pan'],'slow-pan is the frozen native preset');
 // Rejected preset: inject the stale/unknown choice the selector could hold,
 // then the panel must restore the stored value and native state must not move.
 const beforeReject=JSON.stringify(slot(await snapshot()));
 const restored=await evaluate(`(async()=>{const s=document.querySelector('#native-input-0-fx-0-sel_zigz');if(!s)throw Error('missing ZigZ preset');if(![...s.options].some(o=>o.value==='bogus')){const o=document.createElement('option');o.value='bogus';o.textContent='bogus';s.append(o);}s.focus();s.value='bogus';s.dispatchEvent(new Event('change',{bubbles:true}));for(let n=0;n<200;++n){if(s.value!=='bogus')return {value:s.value};await new Promise(r=>setTimeout(r,25));}return {value:s.value};})()`);
 assert.equal(restored.value,'slow-pan','rejected preset returns the selector to the stored value');
 await wait(200);
 assert.equal(JSON.stringify(slot(await snapshot())),beforeReject,'rejected preset leaves native ZigZ state unchanged');
 // Enable through the panel checkbox, then capture the processed output.
 assert.equal(await clickCheckbox('#native-input-0-fx-0-native-zigz-enabled'),true,'ZigZ enabled through its regular control');
 await until(s=>slot(s)?.enabled,'enabled state stored');
 await wait(250);
 const processed=await capture('slow-pan');
 // Depth edit must change the rendered output.
 await edit('#native-input-0-fx-0-zigZDepth',.3,'input');
 const depthState=await until(s=>slot(s)?.parameters?.depth===.3,'depth edit stored');
 assert.equal(depthState.mixer.inputs[0].fxSlots[0].preset,'','a manual depth edit clears the preset index exactly like native');
 await wait(250);
 const depth=await capture('depth-0.3');
 // Bypass must restore the exact dry input PCM.
 assert.equal(await clickCheckbox('#native-input-0-fx-0-native-zigz-enabled'),false,'ZigZ bypassed through its regular control');
 await until(s=>slot(s)?.enabled===false,'bypass state stored');
 await wait(500); // 20 ms ZigZ/final-route fade plus input smoothing.
 const bypass=await capture('bypass');
 const toDry=compare(processed,dry,'processed vs dry');
 const depthToProcessed=compare(depth,processed,'depth edit vs slow-pan');
 const bypassToDry=compare(bypass,dry,'bypass vs dry');
 assert(toDry.peak>0.01,'processed INPUT 0/master output is nonzero: '+JSON.stringify(toDry));
 assert(!toDry.exact&&toDry.maxDiff>1e-3,'processed output differs audibly from bypass/dry: '+JSON.stringify(toDry));
 const slowWidth=width(processed),depthWidth=width(depth);
 assert(!depthToProcessed.exact&&depthToProcessed.maxDiff>1e-4,'depth edit changes the rendered output: '+JSON.stringify(depthToProcessed));
 assert(slowWidth.max>.05&&depthWidth.max>0&&depthWidth.max<slowWidth.max*.75,'depth edit measurably narrows the phase-invariant stereo pan width: '+JSON.stringify({slowWidth,depthWidth}));
 assert(bypassToDry.exact,'bypass restores exact dry input PCM: '+JSON.stringify(bypassToDry));
 // Corroborate that the dry master capture is the performed INPUT 0 signal:
 // mono-left folds the host's 0.25*sin(frame*0.057595865) into both channels.
 let maxSignalDiff=0;
 for(let frame=dry.startFrame;frame<dry.startFrame+Math.min(dry.frames,4800);++frame){
  const i=(frame-dry.startFrame)*2;
  const expected=f32(.25*Math.sin(f32(f32(frame%48000)*f32(.057595865))));
  maxSignalDiff=Math.max(maxSignalDiff,Math.abs(dry.samples[i]-expected),Math.abs(dry.samples[i+1]-dry.samples[i]));
 }
 assert(maxSignalDiff<1e-5,'dry master capture is the unity-monitored performed INPUT 0 signal: '+maxSignalDiff);
 const evidence={block,video:'real WebView2 INPUT 0 workflow on the production processor',sampleRate,
  masterUnityPath:'only Input 0 monitored (mono-left); trim/fader/pan-center/monitor/master all unity',
  captures:{dry:{startFrame:dry.startFrame,frames:dry.frames},slowPan:{startFrame:processed.startFrame,frames:processed.frames},
   depth:{startFrame:depth.startFrame,frames:depth.frames},bypass:{startFrame:bypass.startFrame,frames:bypass.frames}},
  storedPreset:{name:'slow-pan',values:nativeZigZPresets['slow-pan']},
  rejectedPreset:{selectorRestoredTo:restored.value,nativeStateUnchanged:true},
  comparisons:{processedVsDry:toDry,depthVsProcessed:depthToProcessed,bypassVsDry:bypassToDry},
  stereoWidth:{slowPan:slowWidth,depth:depthWidth},
  dryVsSyntheticInputMaxDiff:maxSignalDiff,
  unrun:['listening','physical audio device','hardware input']};
 fs.writeFileSync(path.join(outDir,`input-zigz-${block}-evidence.json`),JSON.stringify(evidence,null,2));
 assert.deepEqual(errors,[],'no browser exceptions');
 console.log(`PASS INPUT 0 ZigZ real WebView2 ${block}: placed Z, all seven native presets, slow-pan enabled, nonzero processed master differs from bypass, depth edit changes output, bypass is exact dry, rejected preset restored; WAVs+evidence in ${outDir}`);
})().catch(error=>{console.error(error);console.error('browser exceptions',JSON.stringify(errors));process.exitCode=1;}).finally(()=>socket?.close());
