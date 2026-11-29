// SPDX-License-Identifier: AGPL-3.0-only
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),wait=ms=>new Promise(r=>setTimeout(r,ms));let socket,errors=[];
(async()=>{
 assert(process.env.AION_MOUSE_TEST_RUN,'Use tools/TestGrizUi.ps1');let target;
 for(let n=0;n<100;++n){try{target=(await(await fetch('http://127.0.0.1:9236/json')).json()).find(t=>t.url.includes('juce.backend'));}catch{}if(target)break;await wait(100);}assert(target);
 socket=new WebSocket(target.webSocketDebuggerUrl);await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});
 let serial=0;const replies=new Map();socket.addEventListener('message',e=>{const r=JSON.parse(e.data);if(r.method==='Runtime.exceptionThrown')errors.push(r.params.exceptionDetails);replies.get(r.id)?.(r);});
 const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++serial,timer=setTimeout(()=>{replies.delete(id);reject(Error(method+' timeout'));},15000);replies.set(id,r=>{clearTimeout(timer);replies.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 const rpc=r=>evaluate('AionNative.request('+JSON.stringify(r)+')'),snapshot=()=>rpc({operation:'snapshot'});
 let injected=0;const directory=path.resolve(__dirname,'../build/windows/Release/wav-export-'+process.argv[2]);
 const inject=async messages=>{const id=++injected,tmp=path.join(directory,'midi-input.tmp');fs.writeFileSync(tmp,JSON.stringify({id,messages}));fs.renameSync(tmp,path.join(directory,'midi-input.json'));for(let n=0;n<150;++n){try{if(Number(fs.readFileSync(path.join(directory,'midi-ack'),'utf8'))===id)return;}catch{}await wait(20);}assert.fail('Z MidiBuffer injection timeout');};
 const until=async(predicate,label)=>{let s;for(let n=0;n<240;++n){s=await snapshot();if(predicate(s))return s;await wait(50);}assert.fail(label+': '+JSON.stringify(s?.tracks?.[0]?{griz:s.tracks[0].griz,busy:s.tracks[0].grizBusy,ready:s.tracks[0].grizReady}:errors));};
 const click=async(selector,button='left',modifiers=0)=>{let r;for(let n=0;n<30;++n){if(!await evaluate('!!document.querySelector('+JSON.stringify(selector)+')')){await wait(150);continue;}await evaluate('document.querySelector('+JSON.stringify(selector)+').scrollIntoView({block:"center",behavior:"instant"})');await wait(150);r=await evaluate('(()=>{const e=document.querySelector('+JSON.stringify(selector)+'),r=e.getBoundingClientRect(),hit=document.elementFromPoint(r.x+r.width/2,r.y+r.height/2);return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:e.disabled,hit:e.contains(hit)};})()');if(!r.disabled&&r.hit)break;}if(r.disabled||!r.hit){console.error('blocked',selector,JSON.stringify(r),await evaluate('JSON.stringify({body:document.body.className,html:document.querySelector("#loop-action-0")?.outerHTML,panel:!!document.querySelector("#native-griz-panel"),controls:document.querySelectorAll("#native-griz-controls input").length,status:document.querySelector("#native-status")?.textContent})'));assert(false,selector+' blocked');}const down=call('Input.dispatchMouseEvent',{type:'mousePressed',x:r.x,y:r.y,button,modifiers,clickCount:1});await wait(20);const up=call('Input.dispatchMouseEvent',{type:'mouseReleased',x:r.x,y:r.y,button,modifiers,clickCount:1});await Promise.all([down,up]);};
 const key=async(key,code,vk)=>{await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk});await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk});};
 const focus=async selector=>{for(let n=0;n<120;++n){if(await evaluate('!!document.querySelector('+JSON.stringify(selector)+')&&!document.querySelector('+JSON.stringify(selector)+').disabled'))break;await wait(20);}assert(await evaluate('!!document.querySelector('+JSON.stringify(selector)+')'),selector+' missing');await evaluate('document.querySelector('+JSON.stringify(selector)+').focus()');};
 await call('Page.enable');await call('Runtime.enable');let ready=false;for(let n=0;n<200;++n){ready=await evaluate('!!document.querySelector("#native-griz-enabled")&&!!document.querySelector("#loop-action-0")&&typeof window.AionNative?.request==="function"');if(ready)break;await wait(100);}assert(ready,'Griz editor initialized');await call('Emulation.setFocusEmulationEnabled',{enabled:true});
 await until(s=>s.audioReady&&s.inputAvailable,'audio active');
 assert(await evaluate('document.querySelectorAll("#native-griz-controls input").length===9&&document.querySelector("#sel_griz").options.length===7'),'nine controls/six presets');
 for(const [id,value] of [['masterGain',1],['inputMonitor',0],['syncMode',0],['autoPlayAfterRecord',0],['metronomeVolume',0]])assert((await rpc({operation:'setParameter',id,value})).ok);
 await click('#loop-action-0');await until(s=>s.tracks[0].state==='recording','record');await wait(300);await click('#loop-action-0');await until(s=>s.tracks[0].state==='stopped','capture');await click('#loop-action-0');
 const take=await until(s=>s.tracks[0].state==='playing'&&s.outputPeak>.001,'audible dry playback');
 const reference=fs.readFileSync(path.resolve(__dirname,'../.reference/Ascii-Looper/Modules/effects.js'),'utf8');
 const start=reference.indexOf('class GristleizerProcessor'),end=reference.indexOf("registerProcessor('gristleizer-processor', GristleizerProcessor);");assert(start>=0&&end>start);
 const worklet='function getWorkletSampleRate(){return sampleRate;}\n'+reference.slice(start,end)+"registerProcessor('gristleizer-processor', GristleizerProcessor);";
 const checkOriginalSlew=async()=>{const clamp=await evaluate(`(${async function(source){
  async function render(slew){const ctx=new OfflineAudioContext(2,4096,48000),url=URL.createObjectURL(new Blob([source],{type:'text/javascript'}));try{await ctx.audioWorklet.addModule(url);}finally{URL.revokeObjectURL(url);}const input=ctx.createBuffer(2,4096,48000);input.getChannelData(0).fill(.1);input.getChannelData(1).fill(-.1);const player=ctx.createBufferSource();player.buffer=input;const node=new AudioWorkletNode(ctx,'gristleizer-processor',{parameterData:{slewLimit:slew,mode:0}});player.connect(node).connect(ctx.destination);player.start();return ctx.startRendering();}
  const a=await render(5),b=await render(1);let error=0,peak=0;for(let ch=0;ch<2;++ch)for(let i=0;i<a.length;++i){error=Math.max(error,Math.abs(a.getChannelData(ch)[i]-b.getChannelData(ch)[i]));peak=Math.max(peak,Math.abs(a.getChannelData(ch)[i]));}return {error,peak};
 }})(${JSON.stringify(worklet)})`);assert(clamp.peak>.01&&clamp.error<=1e-7,'actual original worklet clamps stored slew=5 to effective 1: '+JSON.stringify(clamp));};
 await click('#loop-0-griz');await until(s=>s.tracks[0].griz.enabled&&s.tracks[0].grizReady&&s.outputPeak>.001,'Z row enable');await click('#loop-0-griz + span');
 await focus('#grizRate');await key('Home','Home',36);await key('Tab','Tab',9);await until(s=>s.tracks[0].griz.values.rate===.1&&s.tracks[0].grizReady,'trusted rate slider');
 const controls=[['rate',.1,20],['wave',0,3],['depth',0,1],['bias',0,1],['drive',1,50],['vcfMode',0,2],['makeup',0,4],['slewLimit',0,1],['mix',0,1]];
 for(const [parameter,min,max]of controls)for(const [button,value]of [['Home',min],['End',max]]){const selector='#griz'+parameter[0].toUpperCase()+parameter.slice(1);await focus(selector);await key(button,button,button==='Home'?36:35);await key('Tab','Tab',9);await until(s=>s.tracks[0].griz.values[parameter]===value&&s.tracks[0].grizReady,'trusted '+parameter+' '+button);}
 await focus('#sel_griz');await key('End','End',35);await key('Tab','Tab',9);await until(s=>s.tracks[0].griz.preset==='vinyl-crackle'&&s.tracks[0].griz.values.slewLimit===5&&s.tracks[0].grizReady,'stored slew preset');
 await click('#native-griz-reset');await until(s=>s.tracks[0].grizReady&&s.tracks[0].griz.enabled&&s.tracks[0].griz.values.rate===4&&s.tracks[0].griz.preset==='','Reset retains enable');
 const precise=7.123456789012345,s=await snapshot(),r=await rpc({operation:'griz',track:0,action:'set',parameter:'rate',value:precise,generation:s.generation,expiresAt:Date.now()+3000});assert(r.ok);await until(s=>s.tracks[0].grizReady&&s.tracks[0].griz.values.rate===precise,'exact double bridge');
 assert((await rpc({operation:'midiConfig',action:'enable',enabled:true})).ok);
 for(const [i,[parameter,min,max]]of controls.entries()){
  const selector='#griz'+parameter[0].toUpperCase()+parameter.slice(1),target=170+i;
  await click(selector,'right');await until(s=>s.midi.learnTarget===target,'actual G Learn '+parameter);
  await inject([[177,60+i,0,3,0],[177,60+i,64,3,17]]);
  let expected=min+(max-min)*64/127;if(i===1||i===5)expected=Math.floor(expected+.5);
  await until(s=>s.midi.bindings[target]!==0&&s.midi.learnTarget===-1&&s.tracks[0].griz.values[parameter]===expected,'same-block G Learn '+parameter);
  const step=Number(await evaluate(`document.querySelector(${JSON.stringify(selector)}).step`));let displayed;
  // Native admission can precede the editor's independent snapshot. Wait for
  // the actual DOM value, retaining the original slider quantization limit.
  for(let n=0;n<120;++n){displayed=Number(await evaluate(`document.querySelector(${JSON.stringify(selector)}).value`));if(Math.abs(displayed-expected)<=step/2+1e-9)break;await wait(50);}
  assert(Math.abs(displayed-expected)<=step/2+1e-9,'learned DOM '+parameter+': '+JSON.stringify({displayed,expected,step}));
 }
 // Z uses the same frontend routing; retain its previously unexecuted gesture.
 await click('#zigZDepth','right');await until(s=>s.midi.learnTarget===168,'actual Z Learn');await inject([[177,80,0,3,0],[177,80,64,3,17]]);await until(s=>s.midi.bindings[168]!==0&&s.tracks[0].zigZ.values.depth===64/127,'same-block Z Learn');
 await click('#grizRate','right');await until(s=>s.midi.learnTarget===170,'G restart Learn');await key('Escape','Escape',27);await until(s=>s.midi.learnTarget===-1,'G Escape cancels');
 const before=await snapshot();await call('Page.reload',{ignoreCache:true});await wait(500);await until(s=>JSON.stringify(s.tracks[0].griz)===JSON.stringify(before.tracks[0].griz)&&s.outputPeak>.001&&s.midi.bindings.slice(170,179).every((b,i)=>b===before.midi.bindings[170+i]),'reload retains G, mappings and audio');
 await inject([[177,60,127,3,17]]);await until(s=>s.tracks[0].griz.values.rate===20,'learned G after reload');await click('#grizRate','right',8);await until(s=>s.midi.bindings[170]===0,'G Shift-right-click clears');
 await evaluate("[...document.querySelectorAll('.main-tab-btn')].find(e=>e.textContent.trim()==='LIVE PERFORMANCE').click()");await click('#live-loop-0-griz');await until(s=>!s.tracks[0].griz.enabled&&s.tracks[0].grizReady,'LIVE toggle');
 assert.equal((await snapshot()).tracks[0].waveformId,take.tracks[0].waveformId,'controls never edit PCM');assert.deepEqual(errors,[],'no browser exceptions');
 // The product deliberately forbids scripts/worklets. Run this independent
 // original-audio oracle only after leaving the product document, like the
 // established CompressorWebAudio test; never weaken its CSP or add AudioContext.
 await call('Page.navigate',{url:'about:blank'});let blank=false;for(let n=0;n<80;++n){try{blank=await evaluate("location.href==='about:blank'&&document.readyState==='complete'");}catch{}if(blank)break;await wait(100);}assert(blank,'isolated original worklet page');await checkOriginalSlew();
 console.log('PASS Griz real WebView2 '+process.argv[2]+': all nine slider endpoints, preset/reset, actual reference slew clamp, exact bridge, nine G + Z pointer Learn/MidiBuffer/DOM, Escape/clear, reload/live toggles, nonzero audio');
})().catch(error=>{console.error(error);console.error('browser exceptions',JSON.stringify(errors));process.exitCode=1;}).finally(()=>socket?.close());
