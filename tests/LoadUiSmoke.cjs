// D2b23 actual WebView2 LOAD acceptance on the hardware-free 64-sample host:
// a format-3 IEEE float32 fixture travels through the native chooser completion,
// preparation worker and Engine admission.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const block=Number(process.argv[2]||64);
const directory=path.resolve(__dirname,`../build/windows/Release/wav-export-${block}`);
const port=Number(process.env.AION_LOAD_UI_PORT||9235);
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
const sampleBits=[0x00000000,0x80000000,0x3F800000,0xBF800000,0x3FC00000,0xBFC00000,0x40800000,0xC0800000,
 0x41800000,0xC1800000,0x00000001,0x80000001,0x00800000,0x80800000,0x3DCCCCCD,0x40200000];
const scratch=new DataView(new ArrayBuffer(4));
const samples=sampleBits.map(bits=>{scratch.setUint32(0,bits,true);return scratch.getFloat32(0,true);});
const reloadBits=sampleBits.slice().reverse();
const reloadSamples=reloadBits.map(bits=>{scratch.setUint32(0,bits,true);return scratch.getFloat32(0,true);});
function fixture(bits,rate=48000){
 const frames=bits.length/2,dataBytes=frames*8;
 const buffer=Buffer.alloc(44+dataBytes);
 buffer.write('RIFF',0,'ascii');buffer.writeUInt32LE(36+dataBytes,4);buffer.write('WAVE',8,'ascii');
 buffer.write('fmt ',12,'ascii');buffer.writeUInt32LE(16,16);buffer.writeUInt16LE(3,20);
 buffer.writeUInt16LE(2,22);buffer.writeUInt32LE(rate,24);buffer.writeUInt32LE(rate*8,28);
 buffer.writeUInt16LE(8,32);buffer.writeUInt16LE(32,34);
 buffer.write('data',36,'ascii');buffer.writeUInt32LE(dataBytes,40);
 bits.forEach((value,index)=>buffer.writeUInt32LE(value,44+index*4));
 return buffer;
}
(async()=>{
 fs.mkdirSync(directory,{recursive:true});
 const wavPath=path.join(directory,'load-ui.wav');
 fs.writeFileSync(wavPath,fixture(sampleBits));
 const reloadPath=path.join(directory,'load-ui-reload.wav');
 fs.writeFileSync(reloadPath,fixture(reloadBits));
 const mismatchFrames=1470,mismatchBits=Array.from({length:mismatchFrames*2},()=>0x3E800000); // 0.25f
 const mismatchPath=path.join(directory,'load-ui-mismatch.wav');
 fs.writeFileSync(mismatchPath,fixture(mismatchBits,44100));
 let target;
 for(let n=0;n<100;++n){
  try{const list=await(await fetch(`http://127.0.0.1:${port}/json`)).json();
   target=list.find(t=>t.type==='page'&&t.url.includes('juce.backend'));if(target)break;}catch{}
  await delay(200);
 }
 assert(target,'Native WebView2 page not found');
 const ws=new WebSocket(target.webSocketDebuggerUrl);
 await new Promise((resolve,reject)=>{ws.addEventListener('open',resolve,{once:true});ws.addEventListener('error',reject,{once:true});});
 let seq=0;const requests=new Map();
 ws.addEventListener('message',event=>{const reply=JSON.parse(event.data);if(reply.id&&requests.has(reply.id)){requests.get(reply.id)(reply);requests.delete(reply.id);}});
 const call=(method,params={})=>new Promise((resolve,reject)=>{
  const id=++seq;const timer=setTimeout(()=>{requests.delete(id);reject(Error('CDP timeout '+method));},15000);
  requests.set(id,reply=>{clearTimeout(timer);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});
  ws.send(JSON.stringify({id,method,params}));
 });
 const evaluate=async expression=>{
  const result=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});
  assert(!result.exceptionDetails,JSON.stringify(result.exceptionDetails));return result.result.value;
 };
 await call('Runtime.enable');await call('Page.enable');
 for(let n=0;n<100;++n){
  const ready=await evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`);
  if(ready)break;await delay(150);
 }
 const initial=await evaluate(`AionNative.request({operation:'snapshot'})`);
 assert(initial?.ok&&initial.audioReady,'native audio ready');
 assert.equal(initial.tracks[0].state,'empty','LOAD target starts empty');
 const button=await evaluate(`(()=>{const b=document.querySelector('#loop-0 .loop-load-button');
  return {exists:!!b,text:b?.textContent,disabled:b?.disabled,aria:b?.getAttribute('aria-label')};})()`);
 assert(button.exists&&button.text==='LOAD'&&button.aria==='Loop 1: load WAV','compact LOAD control exists');
 assert.equal(button.disabled,false,'LOAD enabled on an empty loop');
 // Explicit destination injection through the fixture's own mailbox. The
 // production chooser completion and admission are not replaced.
 for(const name of ['load-picker-ack','load-picker.json'])try{fs.unlinkSync(path.join(directory,name));}catch{}
 fs.writeFileSync(path.join(directory,'load-picker.json'),JSON.stringify({path:wavPath}));
 for(let n=0;n<100&&!fs.existsSync(path.join(directory,'load-picker-ack'));++n)await delay(20);
 assert(fs.existsSync(path.join(directory,'load-picker-ack')),'test host accepted the load picker destination');
 await evaluate(`(()=>{const backend=__JUCE__.backend;window.__loadOriginalEmit=backend.emitEvent;window.__loadCalls=[];
  backend.emitEvent=function(event,message){
   if(event==='__juce__invoke'&&message?.params?.[0]?.operation==='chooseLoopFile')window.__loadCalls.push(message.params[0]);
   return window.__loadOriginalEmit.apply(this,arguments);
  };})()`);
 await call('Page.bringToFront');
 const point=await evaluate(`(()=>{const e=document.querySelector('#loop-0 .loop-load-button');
  e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();
  return {x:r.x+r.width/2,y:r.y+r.height/2};})()`);
 const down=call('Input.dispatchMouseEvent',{type:'mousePressed',...point,button:'left',clickCount:1});
 await delay(20);
 const up=call('Input.dispatchMouseEvent',{type:'mouseReleased',...point,button:'left',clickCount:1});
 await Promise.all([down,up]);
 let calls=[];
 for(let n=0;n<100;++n){calls=await evaluate(`window.__loadCalls`);if(calls.length)break;await delay(50);}
 assert.equal(calls.length,1,'one native picker admission per LOAD click');
 assert.equal(calls[0].operation,'chooseLoopFile');
 assert.equal(calls[0].track,0);
 assert.equal(calls[0].generation,initial.generation);
 assert.equal(calls[0].clearEpoch,initial.tracks[0].clearEpoch);
 let loaded,lastState;
 for(let n=0;n<400;++n){
  lastState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  if(!lastState.loadBusy&&lastState.tracks[0].state==='stopped'&&lastState.tracks[0].length===8){loaded=lastState;break;}
  await delay(50);
 }
 assert(loaded,'injected chooser completion reaches stopped 8-frame PCM: '+
  JSON.stringify({loadBusy:lastState?.loadBusy,status:lastState?.loadStatus,track:lastState?.tracks?.[0]}));
 assert(loaded.tracks[0].waveformId>0,'waveform identity installed');
 assert.equal(loaded.tracks[0].sourceChannels,2,'stereo stored channels');
 assert.equal(loaded.tracks[0].startDelay,0,'stopped start0 install');
 assert(loaded.loadStatus.startsWith('Loaded WAV'),'native loaded status');
 assert.equal(loaded.tracks[0].name,'load-ui','loaded WAV basename labels the loop');
 assert(loaded.loadRequest>0,'native load receipt');
 // Exact committed floats through the fixture's existing production export
 // ownership: a waveform id alone would not prove the decoded PCM.
 const clipSerial=Date.now()%900000+1234;
 for(const name of ['clip-float.json','clip-float.bin'])try{fs.unlinkSync(path.join(directory,name));}catch{}
 fs.writeFileSync(path.join(directory,'clip-float-request'),JSON.stringify({track:0,serial:clipSerial}));
 let clipMeta;
 for(let n=0;n<600&&!clipMeta;++n){
  try{const candidate=JSON.parse(fs.readFileSync(path.join(directory,'clip-float.json'),'utf8'));
   if(candidate.serial===clipSerial)clipMeta=candidate;}catch{}
  if(!clipMeta)await delay(20);
 }
 assert(clipMeta?.wrote&&!clipMeta.rejected,'committed loaded PCM exported');
 assert.equal(clipMeta.frames,8,'exact loaded frame count');
 assert.equal(clipMeta.waveformId,loaded.tracks[0].waveformId,'export identity matches the loaded clip');
 const bytes=fs.readFileSync(path.join(directory,'clip-float.bin'));
 assert.equal(bytes.length,8*8,'exact stereo float byte count');
 const copy=bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.length);
 const planes=new Float32Array(copy);
 for(let i=0;i<8;++i){
  assert.equal(planes[i],samples[i*2],'exact decoded float32 left '+i);
  assert.equal(planes[8+i],samples[i*2+1],'exact decoded float32 right '+i);
 }
 const populated=await evaluate(`(()=>{const b=document.querySelector('#loop-0 .loop-load-button');
  return {disabled:b.disabled,text:b.textContent,aria:b.getAttribute('aria-label')};})()`);
 assert.equal(populated.text,'LOAD');
 assert.equal(populated.aria,'Loop 1: load WAV');
 assert.equal(populated.disabled,true,'populated target disables LOAD');
 await delay(150);
 const stable=await evaluate(`AionNative.request({operation:'snapshot'})`);
 assert.equal(stable.tracks[0].waveformId,loaded.tracks[0].waveformId,'loaded identity is stable');
 assert.equal(stable.tracks[0].length,8);
 const renamed=await evaluate(`AionNative.request({operation:'renameLoop',track:0,name:'Loaded Take'})`);
 assert(renamed?.ok,'later native rename accepted');
 const named=await evaluate(`AionNative.request({operation:'snapshot'})`);
 assert.equal(named.tracks[0].name,'Loaded Take','later user rename owns the loaded label');
 assert.equal(named.tracks[0].waveformId,loaded.tracks[0].waveformId,'rename preserves loaded identity');
 // Clear the committed loop and reload it through a second actual LOAD click.
 // This drives the published clear-epoch identity through the same native
 // chooser completion, worker and Engine adoption path.
 const firstWave=loaded.tracks[0].waveformId;
 const clearedEpoch=named.tracks[0].clearEpoch;
 const clearReply=await evaluate(`AionNative.request({operation:'loop',action:'clear',track:0,value:0,generation:${named.generation},expiresAt:Date.now()+4000})`);
 assert(clearReply?.ok,'native clear accepted');
 let empty;
 for(let n=0;n<200;++n){
  const s=await evaluate(`AionNative.request({operation:'snapshot'})`);
  if(!s.loadBusy&&s.tracks[0].state==='empty'&&s.tracks[0].length===0&&s.tracks[0].clearEpoch!==clearedEpoch&&s.tracks[0].name===''){empty=s;break;}
  await delay(50);
 }
 assert(empty,'clear reaches an empty target with a current epoch');
 assert.equal(empty.tracks[0].clearEpoch,clearedEpoch+1,'clear publishes the next epoch');
 assert.equal(empty.tracks[0].waveformId,0,'clear removes waveform identity');
 let reloadButton;
 for(let n=0;n<100;++n){
  reloadButton=await evaluate(`(()=>{const b=document.querySelector('#loop-0 .loop-load-button');
   return {disabled:b.disabled,text:b.textContent};})()`);
  if(!reloadButton.disabled)break;
  await delay(50);
 }
 assert.equal(reloadButton.text,'LOAD');
 assert.equal(reloadButton.disabled,false,'cleared target re-enables LOAD');
 for(const name of ['load-picker-ack','load-picker.json'])try{fs.unlinkSync(path.join(directory,name));}catch{}
 fs.writeFileSync(path.join(directory,'load-picker.json'),JSON.stringify({path:reloadPath}));
 for(let n=0;n<100&&!fs.existsSync(path.join(directory,'load-picker-ack'));++n)await delay(20);
 assert(fs.existsSync(path.join(directory,'load-picker-ack')),'test host accepted the reload destination');
 await evaluate(`window.__loadCalls=[]`);
 await call('Page.bringToFront');
 const reloadPoint=await evaluate(`(()=>{const e=document.querySelector('#loop-0 .loop-load-button');
  e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();
  return {x:r.x+r.width/2,y:r.y+r.height/2};})()`);
 const reloadDown=call('Input.dispatchMouseEvent',{type:'mousePressed',...reloadPoint,button:'left',clickCount:1});
 await delay(20);
 const reloadUp=call('Input.dispatchMouseEvent',{type:'mouseReleased',...reloadPoint,button:'left',clickCount:1});
 await Promise.all([reloadDown,reloadUp]);
 let reloadCalls=[];
 for(let n=0;n<100;++n){reloadCalls=await evaluate(`window.__loadCalls`);if(reloadCalls.length)break;await delay(50);}
 assert.equal(reloadCalls.length,1,'one native picker admission per reload click');
 assert.equal(reloadCalls[0].clearEpoch,empty.tracks[0].clearEpoch,'reload pins the published clear epoch');
 let reloaded,lastReloadState;
 for(let n=0;n<400;++n){
  lastReloadState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  if(!lastReloadState.loadBusy&&lastReloadState.tracks[0].state==='stopped'
    &&lastReloadState.tracks[0].length===8&&lastReloadState.tracks[0].name==='load-ui-reload'){reloaded=lastReloadState;break;}
  await delay(50);
 }
 assert(reloaded,'clear-then-reload reaches stopped 8-frame PCM: '+
  JSON.stringify({loadBusy:lastReloadState?.loadBusy,status:lastReloadState?.loadStatus,track:lastReloadState?.tracks?.[0]}));
 assert(reloaded.tracks[0].waveformId>0&&reloaded.tracks[0].waveformId!==firstWave,'reload installs a new waveform identity');
 assert.equal(reloaded.tracks[0].clearEpoch,empty.tracks[0].clearEpoch,'reload keeps the published clear epoch');
 assert.equal(reloaded.tracks[0].sourceChannels,2,'reload stereo stored channels');
 assert.equal(reloaded.tracks[0].startDelay,0,'reload stopped start0');
 assert(reloaded.loadStatus.startsWith('Loaded WAV'),'reload native loaded status');
 assert(reloaded.loadRequest>0,'reload native receipt');
 const reloadSerial=Date.now()%900000+4321;
 for(const name of ['clip-float.json','clip-float.bin'])try{fs.unlinkSync(path.join(directory,name));}catch{}
 fs.writeFileSync(path.join(directory,'clip-float-request'),JSON.stringify({track:0,serial:reloadSerial}));
 let reloadMeta;
 for(let n=0;n<600&&!reloadMeta;++n){
  try{const candidate=JSON.parse(fs.readFileSync(path.join(directory,'clip-float.json'),'utf8'));
   if(candidate.serial===reloadSerial)reloadMeta=candidate;}catch{}
  if(!reloadMeta)await delay(20);
 }
 assert(reloadMeta?.wrote&&!reloadMeta.rejected,'reloaded PCM exported');
 assert.equal(reloadMeta.frames,8,'exact reloaded frame count');
 assert.equal(reloadMeta.waveformId,reloaded.tracks[0].waveformId,'reload export identity matches');
 const reloadBytes=fs.readFileSync(path.join(directory,'clip-float.bin'));
 assert.equal(reloadBytes.length,8*8,'exact reloaded stereo float byte count');
 const reloadCopy=reloadBytes.buffer.slice(reloadBytes.byteOffset,reloadBytes.byteOffset+reloadBytes.length);
 const reloadPlanes=new Float32Array(reloadCopy);
 for(let i=0;i<8;++i){
  assert.equal(reloadPlanes[i],reloadSamples[i*2],'exact reloaded float32 left '+i);
  assert.equal(reloadPlanes[8+i],reloadSamples[i*2+1],'exact reloaded float32 right '+i);
 }
 // A 44.1 kHz file loads through the same actual LOAD click on this 48 kHz
 // host. Preparation converts it to the current rate: 1470 frames -> 1600.
 const mismatchClearEpoch=reloaded.tracks[0].clearEpoch;
 const mismatchClear=await evaluate(`AionNative.request({operation:'loop',action:'clear',track:0,value:0,generation:${reloaded.generation},expiresAt:Date.now()+4000})`);
 assert(mismatchClear?.ok,'native clear before mismatched load accepted');
 let mismatchEmpty;
 for(let n=0;n<200;++n){
  const s=await evaluate(`AionNative.request({operation:'snapshot'})`);
  if(!s.loadBusy&&s.tracks[0].state==='empty'&&s.tracks[0].length===0&&s.tracks[0].clearEpoch!==mismatchClearEpoch){mismatchEmpty=s;break;}
  await delay(50);
 }
 assert(mismatchEmpty,'mismatched-load target is empty with a current epoch');
 let mismatchButton;
 for(let n=0;n<100;++n){
  mismatchButton=await evaluate(`(()=>{const b=document.querySelector('#loop-0 .loop-load-button');
   return {disabled:b.disabled,text:b.textContent};})()`);
  if(!mismatchButton.disabled)break;
  await delay(50);
 }
 assert.equal(mismatchButton.text,'LOAD');
 assert.equal(mismatchButton.disabled,false,'cleared target re-enables LOAD for mismatched import');
 for(const name of ['load-picker-ack','load-picker.json'])try{fs.unlinkSync(path.join(directory,name));}catch{}
 fs.writeFileSync(path.join(directory,'load-picker.json'),JSON.stringify({path:mismatchPath}));
 for(let n=0;n<100&&!fs.existsSync(path.join(directory,'load-picker-ack'));++n)await delay(20);
 assert(fs.existsSync(path.join(directory,'load-picker-ack')),'test host accepted the mismatched destination');
 await evaluate(`window.__loadCalls=[]`);
 await call('Page.bringToFront');
 const mismatchPoint=await evaluate(`(()=>{const e=document.querySelector('#loop-0 .loop-load-button');
  e.scrollIntoView({block:'center',behavior:'instant'});const r=e.getBoundingClientRect();
  return {x:r.x+r.width/2,y:r.y+r.height/2};})()`);
 const mismatchDown=call('Input.dispatchMouseEvent',{type:'mousePressed',...mismatchPoint,button:'left',clickCount:1});
 await delay(20);
 const mismatchUp=call('Input.dispatchMouseEvent',{type:'mouseReleased',...mismatchPoint,button:'left',clickCount:1});
 await Promise.all([mismatchDown,mismatchUp]);
 let mismatchCalls=[];
 for(let n=0;n<100;++n){mismatchCalls=await evaluate(`window.__loadCalls`);if(mismatchCalls.length)break;await delay(50);}
 assert.equal(mismatchCalls.length,1,'one native picker admission per mismatched LOAD click');
 assert.equal(mismatchCalls[0].clearEpoch,mismatchEmpty.tracks[0].clearEpoch,'mismatched load pins the published clear epoch');
 let mismatchLoaded,lastMismatchState;
 for(let n=0;n<600;++n){
  lastMismatchState=await evaluate(`AionNative.request({operation:'snapshot'})`);
  if(!lastMismatchState.loadBusy&&lastMismatchState.tracks[0].state==='stopped'
    &&lastMismatchState.tracks[0].length===1600&&lastMismatchState.tracks[0].name==='load-ui-mismatch'){mismatchLoaded=lastMismatchState;break;}
  await delay(50);
 }
 assert(mismatchLoaded,'mismatched 44.1 kHz load reaches stopped 1600-frame PCM: '+
  JSON.stringify({loadBusy:lastMismatchState?.loadBusy,status:lastMismatchState?.loadStatus,track:lastMismatchState?.tracks?.[0]}));
 assert.equal(mismatchLoaded.sampleRate,48000,'engine remains at 48 kHz');
 assert.equal(mismatchLoaded.tracks[0].sourceChannels,2,'mismatched stereo identity');
 assert.equal(mismatchLoaded.tracks[0].startDelay,0,'mismatched stopped start0');
 assert(mismatchLoaded.loadStatus.startsWith('Loaded WAV'),'mismatched native loaded status');
 assert(mismatchLoaded.tracks[0].waveformId>0,'mismatched waveform identity installed');
 const mismatchSerial=Date.now()%900000+8765;
 for(const name of ['clip-float.json','clip-float.bin'])try{fs.unlinkSync(path.join(directory,name));}catch{}
 fs.writeFileSync(path.join(directory,'clip-float-request'),JSON.stringify({track:0,serial:mismatchSerial}));
 let mismatchMeta;
 for(let n=0;n<600&&!mismatchMeta;++n){
  try{const candidate=JSON.parse(fs.readFileSync(path.join(directory,'clip-float.json'),'utf8'));
   if(candidate.serial===mismatchSerial)mismatchMeta=candidate;}catch{}
  if(!mismatchMeta)await delay(20);
 }
 assert(mismatchMeta?.wrote&&!mismatchMeta.rejected,'mismatched PCM exported');
 assert.equal(mismatchMeta.frames,1600,'rounded mismatched frame count');
 assert.equal(mismatchMeta.waveformId,mismatchLoaded.tracks[0].waveformId,'mismatched export identity matches');
 const mismatchBytes=fs.readFileSync(path.join(directory,'clip-float.bin'));
 assert.equal(mismatchBytes.length,1600*8,'mismatched stereo float byte count');
 const mismatchCopy=mismatchBytes.buffer.slice(mismatchBytes.byteOffset,mismatchBytes.byteOffset+mismatchBytes.length);
 const mismatchPlanes=new Float32Array(mismatchCopy);
 for(let i=200;i<1400;++i){
  assert(Math.abs(mismatchPlanes[i]-0.25)<1e-3,'converted interior left '+i);
  assert(Math.abs(mismatchPlanes[1600+i]-0.25)<1e-3,'converted interior right '+i);
 }
 await evaluate(`__JUCE__.backend.emitEvent=window.__loadOriginalEmit;delete window.__loadOriginalEmit;delete window.__loadCalls;`);
 console.log(`PASS: actual WebView2 ${block}-sample LOAD click drove the injected native float32 picker completion/admission to exact stopped stereo PCM, stable waveform identity and disabled LOAD, then cleared and reloaded through a second native picker to new identity/exact PCM, and loaded a 44.1 kHz file into the 48 kHz engine as a converted 1600-frame stereo clip (OS dialog not opened)`);
 ws.close();
})().catch(error=>{console.error('FAIL:',error);process.exit(1);});
