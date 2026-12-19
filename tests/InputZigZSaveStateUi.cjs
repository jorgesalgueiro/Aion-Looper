// SPDX-License-Identifier: AGPL-3.0-only
// INPUT 0 ZigZ saved-state round trip: real WebView2 project SAVE/LOAD through
// the production project path, then fresh rendered master stereo PCM at the
// requested block size. Only Input 0 is monitored at unity trim/fader/pan/
// monitor/master, so the performed INPUT 0 signal is the captured master.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const wait=ms=>new Promise(r=>setTimeout(r,ms)),f32=Math.fround;
const block=Number(process.argv[2]||64);
assert(block===64||block===128,'Use 64/128 samples.');
const repo=path.resolve(__dirname,'..');
const runDir=path.join(repo,'build/windows/Release','wav-export-'+block);
const outDir=process.env.AION_INPUT_ZIGZ_OUT;
assert(outDir,'Use tools/TestInputZigZSaveStateUi.ps1 with its owned host.');
fs.mkdirSync(outDir,{recursive:true});
const projectFile=path.join(runDir,'project-ui.aionp');
const sampleRate=48000;
const captureFile=path.join(runDir,'output-capture.json'),captureBin=path.join(runDir,'output-capture.bin');
const captureStarted=path.join(runDir,'output-capture-started'),captureRejected=path.join(runDir,'output-capture-rejected.json');
// Frozen native source/core/ZigZSettings.h values. The saved state must restore exactly these.
const slowPan=[.5,.8,0];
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
 const slot=s=>(s?.mixer?.inputs?.[0]?.fxSlots||[]).find(fx=>fx.backend==='native:zigZ')||null;
 const statusText=()=>evaluate(`document.getElementById('native-status')?.textContent||''`);
 const panelState=()=>evaluate(`(()=>{const sel=document.querySelector('#native-input-0-fx-0-sel_zigz'),en=document.querySelector('#native-input-0-fx-0-native-zigz-enabled'),chain=document.querySelector('#native-input-fx-chain');return {chain:chain?chain.value:null,selector:sel?sel.value:null,enabled:en?en.checked:null};})()`);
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
 // different times are compared at the same input phase.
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
 const summary=cap=>({label:cap.label,startFrame:cap.startFrame,frames:cap.frames,generation:cap.generation});
 const receipt={block,video:'real WebView2 INPUT 0 ZigZ project SAVE/LOAD on the production processor',
  projectArchive:projectFile,restoredFields:null,lostFields:null,audio:null,
  unrun:['listening','physical audio device','hardware input']};
 const writeReceipt=()=>fs.writeFileSync(path.join(outDir,`input-zigz-save-state-${block}-receipt.json`),JSON.stringify(receipt,null,2));
 // Dry reference: no FX placement at all.
 const dry=await capture('dry');
 // Place Z through the real input chain field, select slow-pan and enable it.
 await edit('#native-input-fx-chain','Z');
 const placed=await until(s=>slot(s)?.slot===0,'INPUT 0 ZigZ placement');
 assert(placed.mixer.inputs[0].fxSlots.length===1,'only Z is placed');
 await waitDom(`!!document.querySelector('#native-input-0-fx-0-sel_zigz')&&!!document.querySelector('#native-input-0-fx-0-native-zigz-enabled')`,'shared regular ZigZ panel rendered for INPUT 0');
 await edit('#native-input-0-fx-0-sel_zigz','slow-pan');
 const slow=await until(s=>slot(s)?.preset==='slow-pan','slow-pan stored');
 assert.deepEqual([slow.mixer.inputs[0].fxSlots[0].parameters.rate,slow.mixer.inputs[0].fxSlots[0].parameters.depth,slow.mixer.inputs[0].fxSlots[0].parameters.phase],slowPan,'slow-pan is the frozen native preset');
 assert.equal(await clickCheckbox('#native-input-0-fx-0-native-zigz-enabled'),true,'ZigZ enabled through its regular control');
 await until(s=>slot(s)?.enabled,'enabled state stored');
 await wait(250);
 // Record every field the reload must restore, then capture the pre-save sound.
 const beforeSlot=slot(await snapshot());
 const beforeUi=await panelState();
 const before={backend:beforeSlot.backend,slot:beforeSlot.slot,preset:beforeSlot.preset,
  rate:beforeSlot.parameters.rate,depth:beforeSlot.parameters.depth,phase:beforeSlot.parameters.phase,enabled:beforeSlot.enabled};
 const preSave=await capture('slow-pan-pre-save');const preWidth=width(preSave);
 // Save through the real project-save path (host-injected destination only).
 await evaluate(`(()=>{const f=document.getElementById('projectName');if(f){f.value='INPUT 0 ZigZ round-trip';f.dispatchEvent(new Event('input',{bubbles:true}));f.dispatchEvent(new Event('change',{bubbles:true}));}return true;})()`);
 await wait(300);
 await evaluate(`document.getElementById('btnSaveProj').click()`);
 let status='';
 for(let n=0;n<300&&!fs.existsSync(projectFile);++n){status=await statusText();await wait(100);}
 assert(fs.existsSync(projectFile),'GUI SAVE created the injected archive; status='+status);
 for(let n=0;n<300;++n){status=await statusText();if(status.includes('Project saved'))break;await wait(100);}
 assert(status.includes('Project saved'),'GUI status reports the terminal save; status='+status);
 // Reload through the real project-open path (same injected destination).
 await evaluate(`document.getElementById('btnLoadProj').click()`);
 let opened=false,confirmAccepted=false;
 for(let n=0;n<600;++n){
  const s=await snapshot();
  if(!confirmAccepted){
   const visible=await evaluate(`(()=>{const p=document.getElementById('native-project-replace-confirm');return !!p&&getComputedStyle(p).display!=='none';})()`);
   if(visible){await evaluate(`document.getElementById('native-project-replace-accept').click()`);confirmAccepted=true;}
  }
  if(s.projectOpenState==='opened'&&!s.projectOpenBusy){opened=true;break;}
  await wait(100);
 }
 assert(opened,'confirmed project LOAD completes');
 for(let n=0;n<200;++n){if((await evaluate(`document.getElementById('btnLoadProj').textContent.trim()`))==='LOAD PROJ')break;await wait(50);}
 await until(s=>s.audioReady&&s.inputAvailable,'audio ready after project load');
 await evaluate(`document.querySelectorAll('.main-tab-btn')[0].click()`);
 await evaluate(`document.getElementById('native-fx-tab-input-0').click()`);
 let afterSlot=null;
 for(let n=0;n<300;++n){afterSlot=slot(await snapshot());if(afterSlot&&afterSlot.preset==='slow-pan'&&afterSlot.enabled===true)break;await wait(50);}
 const afterUi=await panelState();
 const after=afterSlot?{backend:afterSlot.backend,slot:afterSlot.slot,preset:afterSlot.preset,
  rate:afterSlot.parameters.rate,depth:afterSlot.parameters.depth,phase:afterSlot.parameters.phase,enabled:afterSlot.enabled}:{};
 const near=(a,b)=>typeof a==='number'&&typeof b==='number'&&Math.abs(a-b)<=1e-12;
 const fields={};
 for(const key of ['backend','slot','preset','enabled'])
  fields[key]={before:before[key],after:after[key]??null,restored:before[key]===after[key]};
 for(const key of ['rate','depth','phase'])
  fields[key]={before:before[key],after:after[key]??null,restored:near(before[key],after[key])};
 fields.chainUi={before:beforeUi.chain,after:afterUi.chain,restored:beforeUi.chain===afterUi.chain};
 fields.selectorUi={before:beforeUi.selector,after:afterUi.selector,restored:beforeUi.selector===afterUi.selector};
 fields.enabledUi={before:beforeUi.enabled,after:afterUi.enabled,restored:beforeUi.enabled===afterUi.enabled};
 const lost=Object.entries(fields).filter(([,v])=>!v.restored).map(([k])=>k);
 receipt.restoredFields=fields;receipt.lostFields=lost;writeReceipt();
 assert.deepEqual(lost,[],'every ZigZ field is restored by the project round trip: '+JSON.stringify(fields));
 // Fresh post-reload audio: nonzero processed output differing from dry, with
 // a phase-invariant stereo-width RMS comparable to the pre-save slow-pan take.
 const post=await capture('slow-pan-after-reload');const postWidth=width(post);
 const postVsDry=compare(post,dry,'after reload processed vs dry');
 assert(postVsDry.peak>0.01,'post-reload processed INPUT 0/master output is nonzero: '+JSON.stringify(postVsDry));
 assert(!postVsDry.exact&&postVsDry.maxDiff>1e-3,'post-reload processed output differs audibly from dry: '+JSON.stringify(postVsDry));
 const widthRatio=postWidth.rms/Math.max(1e-12,preWidth.rms);
 assert(widthRatio>0.75&&widthRatio<1.33,'post-reload stereo-width RMS is comparable to pre-save slow-pan (LFO phase may differ): '+JSON.stringify({preWidth,postWidth,widthRatio}));
 // Bypass through the regular control and prove exact dry restoration.
 assert.equal(await clickCheckbox('#native-input-0-fx-0-native-zigz-enabled'),false,'ZigZ bypassed through its regular control after reload');
 await until(s=>slot(s)?.enabled===false,'bypass state stored after reload');
 await wait(500); // 20 ms ZigZ/final-route fade plus input smoothing.
 const bypass=await capture('bypass-after-reload');
 const bypassVsDry=compare(bypass,dry,'after reload bypass vs dry');
 assert(bypassVsDry.exact,'after reload bypass restores exact dry input PCM: '+JSON.stringify(bypassVsDry));
 receipt.audio={captures:{dry:summary(dry),preSave:summary(preSave),postReload:summary(post),bypass:summary(bypass)},
  stereoWidth:{preSave:preWidth,postReload:postWidth,ratio:widthRatio},
  comparisons:{postReloadVsDry:postVsDry,bypassVsDry}};
 writeReceipt();
 assert.deepEqual(errors,[],'no browser exceptions');
 console.log(`PASS INPUT 0 ZigZ saved-state round trip ${block}: Z placed, slow-pan selected and enabled, project SAVE/LOAD restored chain/slot/preset/rate/depth/phase/enabled exactly, post-reload master is nonzero and differs from dry with comparable stereo-width RMS, bypass is exact dry; WAVs+receipt in ${outDir}`);
})().catch(error=>{console.error(error);console.error('browser exceptions',JSON.stringify(errors));process.exitCode=1;}).finally(()=>socket?.close());
