// D2b20.2 actual WebView2 LOAD acceptance on the hardware-free 64-sample host.
// The test host injects one explicit destination; the real LOAD click still
// travels through the native chooser completion, preparation worker and Engine
// admission. The OS file dialog itself remains a separate, unrun gate.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const block=Number(process.argv[2]||64);
const directory=path.resolve(__dirname,`../build/windows/Release/wav-export-${block}`);
const port=Number(process.env.AION_LOAD_UI_PORT||9235);
const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
const samples=[-32768,32767,-16384,16384,-1,1,0,0,1111,-2222,3333,-4444,5555,-6666,7777,-8888];
function fixture(){
 const frames=samples.length/2,dataBytes=frames*4;
 const buffer=Buffer.alloc(44+dataBytes);
 buffer.write('RIFF',0,'ascii');buffer.writeUInt32LE(36+dataBytes,4);buffer.write('WAVE',8,'ascii');
 buffer.write('fmt ',12,'ascii');buffer.writeUInt32LE(16,16);buffer.writeUInt16LE(1,20);
 buffer.writeUInt16LE(2,22);buffer.writeUInt32LE(48000,24);buffer.writeUInt32LE(48000*4,28);
 buffer.writeUInt16LE(4,32);buffer.writeUInt16LE(16,34);
 buffer.write('data',36,'ascii');buffer.writeUInt32LE(dataBytes,40);
 samples.forEach((value,index)=>buffer.writeInt16LE(value,44+index*2));
 return buffer;
}
(async()=>{
 fs.mkdirSync(directory,{recursive:true});
 const wavPath=path.join(directory,'load-ui.wav');
 fs.writeFileSync(wavPath,fixture());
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
  assert.equal(planes[i],samples[i*2]/32768,'exact decoded left PCM '+i);
  assert.equal(planes[8+i],samples[i*2+1]/32768,'exact decoded right PCM '+i);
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
 await evaluate(`__JUCE__.backend.emitEvent=window.__loadOriginalEmit;delete window.__loadOriginalEmit;delete window.__loadCalls;`);
 console.log(`PASS: actual WebView2 ${block}-sample LOAD click drove the injected native picker completion/admission to exact stopped stereo PCM, stable waveform identity and disabled LOAD (OS dialog not opened)`);
 ws.close();
})().catch(error=>{console.error('FAIL:',error);process.exit(1);});
