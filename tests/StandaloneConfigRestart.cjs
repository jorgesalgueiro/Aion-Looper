// Actual two-process Standalone Config regression: visible driver/device/rate/
// buffer changes persist across a real app restart, unavailable devices fail
// honestly, and visible Config SCAN FOLDERS/CANCEL operate on recursive
// metadata-only VST3/LV2 fixtures without loading unknown binaries.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const {spawn,execFileSync}=require('node:child_process');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
const repo=path.resolve(__dirname,'..');
const exe=path.join(repo,'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe');
const port=9237;
const runId=Date.now().toString(36)+'-'+Math.random().toString(36).slice(2,8);
const base=path.join(os.tmpdir(),'aion-config-restart-'+runId);
const settings=path.join(base,'settings');
const fixtures=path.join(base,'fixtures');
fs.mkdirSync(settings,{recursive:true});
fs.mkdirSync(fixtures,{recursive:true});
function writeLv2(bundle,uri,name,instrument){
 fs.mkdirSync(bundle,{recursive:true});
 fs.writeFileSync(path.join(bundle,'manifest.ttl'),
  '@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n'+
  '@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .\n\n'+
  '<'+uri+'>\n    a lv2:Plugin ;\n    lv2:binary <aion-test.so> ;\n'+
  '    rdfs:seeAlso <plugin.ttl> .\n','utf8');
 fs.writeFileSync(path.join(bundle,'plugin.ttl'),
  '@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n'+
  '@prefix doap: <http://usefulinc.com/ns/doap#> .\n\n'+
  '<'+uri+'>\n    a lv2:Plugin'+(instrument?', lv2:GeneratorPlugin':'')+' ;\n'+
  '    doap:name "'+name+'" ;\n'+
  '    lv2:port [\n        a lv2:AudioPort, lv2:OutputPort ;\n        lv2:index 0 ;\n        lv2:symbol "out_l" ;\n        lv2:name "Out L" ;\n    ], [\n        a lv2:AudioPort, lv2:OutputPort ;\n        lv2:index 1 ;\n        lv2:symbol "out_r" ;\n        lv2:name "Out R" ;\n    ] .\n','utf8');
}
function writeVst3(bundle,name,cid,category){
 const resources=path.join(bundle,'Contents','Resources');
 fs.mkdirSync(resources,{recursive:true});
 fs.writeFileSync(path.join(resources,'moduleinfo.json'),JSON.stringify({
  Name:'Aion Config Restart Fixture',Version:'1.0',
  'Factory Info':{Vendor:'Aion Scan Test',URL:'https://aion.invalid','E-Mail':'mailto:scan@aion.invalid',
   Flags:{Unicode:true,'Classes Discardable':false,'Component Non Discardable':false}},
  Classes:[{CID:cid,Category:'Audio Module Class',Name:name,Vendor:'Aion Scan Test',Version:'1.0',
   SDKVersion:'VST 3.7.4','Sub Categories':[category],'Class Flags':0,Cardinality:2147483647,Snapshots:[]}]
 },null,2),'utf8');
}
const fixtureRoot=path.join(fixtures,'config scan root with spaces');
writeLv2(path.join(fixtureRoot,'nested','nested.lv2'),'http://aion.invalid/config/nested','Config Nested LV2',true);
writeVst3(path.join(fixtureRoot,'nested','nested.vst3'),'Config Nested VST3','41494F4E434647000000000000000001','Fx');
const slowRoot=path.join(fixtures,'slow scan root');
fs.mkdirSync(slowRoot,{recursive:true});
for(let d=0;d<180;d++){
 const sub=path.join(slowRoot,'d'+String(d).padStart(3,'0'));
 fs.mkdirSync(sub,{recursive:true});
 for(let f=0;f<24;f++)fs.writeFileSync(path.join(sub,'noise-'+f+'.txt'),'x');
}
let activeChild=null;
let activeSocket=null;
function killTree(child){
 if(!child)return;
 try{execFileSync('taskkill',['/PID',String(child.pid),'/T','/F'],{stdio:'ignore',timeout:10000});}catch{}
 try{child.kill();}catch{}
}
async function portInUse(){
 try{const r=await fetch(`http://127.0.0.1:${port}/json`);return r.ok;}catch{return false;}
}
async function waitPortClosed(){
 for(let n=0;n<120;n++){
  if(!await portInUse())return;
  await delay(100);
 }
 throw Error('CDP port '+port+' did not close after owned Standalone exit');
}
async function launch(tag){
 const profile=path.join(base,'profile-'+tag);
 const cli=path.join(base,'cli-'+tag);
 fs.mkdirSync(profile,{recursive:true});
 fs.mkdirSync(cli,{recursive:true});
 const env={...process.env,
  WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS:`--remote-debugging-address=127.0.0.1 --remote-debugging-port=${port} --disable-background-timer-throttling --disable-renderer-backgrounding`,
  WEBVIEW2_USER_DATA_FOLDER:profile,
  AION_CLI_DIR:cli,
  AION_STANDALONE_SETTINGS_DIR:settings};
 const child=spawn(exe,[],{env,stdio:'ignore',windowsHide:true});
 activeChild=child;
 let target;
 const deadline=Date.now()+120000;
 while(Date.now()<deadline&&!target){
  if(child.exitCode!==null)throw Error('Standalone '+tag+' exited before WebView target: '+child.exitCode);
  try{
   const list=await(await fetch(`http://127.0.0.1:${port}/json`)).json();
   target=list.find(t=>t.type==='page'&&t.url.startsWith('https://juce.backend'));
  }catch{}
  if(!target)await delay(150);
 }
 assert(target,'Standalone '+tag+' WebView2 page');
 const ws=new WebSocket(target.webSocketDebuggerUrl);
 activeSocket=ws;
 await new Promise((resolve,reject)=>{ws.addEventListener('open',resolve,{once:true});ws.addEventListener('error',reject,{once:true});});
 let seq=0;const pending=new Map();
 ws.addEventListener('message',event=>{
  const reply=JSON.parse(event.data);
  if(reply.id&&pending.has(reply.id)){pending.get(reply.id)(reply);pending.delete(reply.id);}
 });
 const call=(method,params={})=>new Promise((resolve,reject)=>{
  const id=++seq;
  const timer=setTimeout(()=>{pending.delete(id);reject(Error('CDP timeout '+method));},20000);
  pending.set(id,reply=>{clearTimeout(timer);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});
  ws.send(JSON.stringify({id,method,params}));
 });
 const evaluate=async expression=>{
  const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});
  assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));
  return r.result.value;
 };
 const wait=async(expression,label,attempts=300)=>{
  for(let n=0;n<attempts;n++){
   if(await evaluate(expression))return;
   await delay(50);
  }
  throw Error('Timed out: '+label);
 };
 const request=fields=>evaluate(`AionNative.request(${JSON.stringify(fields)})`);
 const edit=async(selector,value,event='change')=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.focus();e.value=${JSON.stringify(value)};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}));return e.value;})()`);
 const close=async()=>{
  try{ws.close();}catch{}
  if(activeSocket===ws)activeSocket=null;
  killTree(child);
  activeChild=null;
  await waitPortClosed();
 };
 return {child,ws,evaluate,wait,request,edit,close};
}
async function waitAppReady(app,label){
 for(let n=0;n<1200;n++){
  try{
   if(await app.evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20&&!!document.getElementById('native-config-extra')&&document.getElementById('native-config-audio-type')?.options.length>0&&!document.getElementById('native-config-audio-apply')?.disabled`))return;
  }catch{}
  await delay(100);
 }
 throw Error('Timed out waiting for '+label+' Standalone page and Config');
}
const readControls=app=>app.evaluate(`(()=>{
 const read=id=>{const e=document.getElementById(id);return {value:e?.value??'',options:[...(e?.options||[])].map(o=>o.value).filter(v=>v!=='')};};
 return {type:read('native-config-audio-type'),output:read('native-config-audio-output'),input:read('native-config-audio-input'),rate:read('native-config-audio-rate'),buffer:read('native-config-audio-buffer'),status:document.getElementById('native-config-audio-status')?.textContent||'',pluginStatus:document.getElementById('native-config-plugin-status')?.textContent||''};
})()`);
async function applyVisibleAudio(app,fields,label){
 const preStatus=await app.evaluate(`document.getElementById('native-config-audio-status').textContent`);
 const beforeReply=await app.request({operation:'audioConfig',action:'get'});
 assert(beforeReply.ok,'audioConfig get before '+label);
 const before=beforeReply.audioConfig;
 if(fields.type!==undefined)await app.edit('#native-config-audio-type',String(fields.type));
 if(fields.output!==undefined)await app.edit('#native-config-audio-output',String(fields.output));
 if(fields.input!==undefined)await app.edit('#native-config-audio-input',String(fields.input));
 if(fields.rate!==undefined)await app.edit('#native-config-audio-rate',String(fields.rate));
 if(fields.buffer!==undefined)await app.edit('#native-config-audio-buffer',String(fields.buffer));
 await app.evaluate(`document.getElementById('native-config-audio-apply').click()`);
 for(let n=0;n<400;n++){
  const state=await app.evaluate(`(()=>{const b=document.getElementById('native-config-audio-apply');return {disabled:!!b.disabled,status:document.getElementById('native-config-audio-status').textContent};})()`);
  if(!state.disabled){
   const reply=await app.request({operation:'audioConfig',action:'get'});
   assert(reply.ok,'audioConfig get after '+label);
   const audio=reply.audioConfig;
   const matches=(fields.type===undefined||audio.currentType===String(fields.type))
    &&(fields.output===undefined||audio.setup.outputDeviceName===String(fields.output))
    &&(fields.input===undefined||audio.setup.inputDeviceName===String(fields.input))
    &&(fields.rate===undefined||Math.abs(Number(audio.currentRate)-Number(fields.rate))<1e-6);
   const changed=audio.currentType!==before.currentType
    ||audio.setup.outputDeviceName!==before.setup.outputDeviceName
    ||audio.setup.inputDeviceName!==before.setup.inputDeviceName
    ||Math.abs(Number(audio.currentRate)-Number(before.currentRate))>1e-6
    ||Math.abs(Number(audio.currentBufferSize)-Number(before.currentBufferSize))>1e-6
    ||Math.abs(Number(audio.setup.sampleRate)-Number(before.setup.sampleRate))>1e-6
    ||Math.abs(Number(audio.setup.bufferSize)-Number(before.setup.bufferSize))>1e-6;
   if(state.status.includes('Audio settings saved')&&matches&&changed)
    return {ok:true,status:state.status,audio};
   if(!state.status.includes('Audio settings saved')&&state.status!==preStatus)
    return {ok:false,status:state.status,audio};
  }
  await delay(50);
 }
 throw Error('Timed out applying visible audio config: '+label);
}
async function configureAudioAndVerifyFailure(app){
 await app.evaluate(`(()=>{const p=document.getElementById('native-config-extra');p.style.scrollMarginTop='16px';p.scrollIntoView({behavior:'instant',block:'start'});})()`);
 assert(await app.evaluate(`document.getElementById('native-config-extra').getBoundingClientRect().height>0&&document.getElementById('native-config-audio-type').options.length>0&&!document.getElementById('native-config-audio-apply').disabled`),'visible Standalone Config audio controls');
 const before=await app.request({operation:'audioConfig',action:'get'});
 assert(before.ok&&before.audioConfig?.standalone&&before.audioConfig.deviceOpen,'initial Standalone audio device open');
 // Honest unavailable-driver and unavailable-device rejection, including a
 // stale visible output selection that must render the native error and keep
 // the live device unchanged.
 const bogus=await app.request({operation:'audioConfig',action:'set',type:'Bogus Driver'});
 assert(!bogus.ok&&bogus.error.includes('unavailable')&&bogus.audioConfig.currentType===before.audioConfig.currentType&&bogus.audioConfig.deviceOpen===true,'unavailable driver rejected honestly without state change');
 const missingOutput=await app.request({operation:'audioConfig',action:'set',outputDeviceName:'Aion Missing Output Device'});
 assert(!missingOutput.ok&&missingOutput.error.includes('No such device')&&missingOutput.audioConfig.currentType===before.audioConfig.currentType&&missingOutput.audioConfig.deviceOpen===true,'unavailable output device rejected honestly without state change');
 const missingInput=await app.request({operation:'audioConfig',action:'set',inputDeviceName:'Aion Missing Input Device'});
 assert(!missingInput.ok&&missingInput.error.includes('No such device')&&missingInput.audioConfig.currentType===before.audioConfig.currentType&&missingInput.audioConfig.deviceOpen===true,'unavailable input device rejected honestly without state change');
 const staleOutput=before.audioConfig.setup.outputDeviceName;
 await app.evaluate(`(()=>{const s=document.getElementById('native-config-audio-output');const o=document.createElement('option');o.value='Aion Stale Unavailable Output';o.textContent=o.value;s.appendChild(o);s.value=o.value;})()`);
 const preStale=await app.evaluate(`document.getElementById('native-config-audio-status').textContent`);
 await app.evaluate(`document.getElementById('native-config-audio-apply').click()`);
 let staleStatus='';
 for(let n=0;n<200;n++){
  const state=await app.evaluate(`({disabled:!!document.getElementById('native-config-audio-apply').disabled,status:document.getElementById('native-config-audio-status').textContent,value:document.getElementById('native-config-audio-output').value})`);
  if(!state.disabled&&state.status!==preStale){staleStatus=state.status;break;}
  await delay(50);
 }
 assert(staleStatus.includes('No such device')&&!staleStatus.includes('Audio settings saved'),'visible Config Apply surfaces unavailable device error honestly: '+staleStatus);
 const afterStale=await app.request({operation:'audioConfig',action:'get'});
 assert(afterStale.ok&&afterStale.audioConfig.deviceOpen&&afterStale.audioConfig.currentType===before.audioConfig.currentType&&afterStale.audioConfig.setup.outputDeviceName===staleOutput,'stale visible device selection leaves live audio state unchanged');
 return before.audioConfig;
}
(async()=>{
 assert(fs.existsSync(exe),'Standalone executable missing: '+exe);
 assert(!await portInUse(),'CDP port '+port+' is already in use');
 try{
  // Process 1: exercise visible Config audio selection and plugin folders/scans.
  let app1=await launch('p1');
  let finalAudio=null;
  let changed={};
  try{
   await waitAppReady(app1,'process 1');
   const initial=await configureAudioAndVerifyFailure(app1);
   const readCfg=async()=>{const r=await app1.request({operation:'audioConfig',action:'get'});assert(r.ok);return r.audioConfig;};
   let controls=await readControls(app1);
   const typeInfo=name=>initial.types.find(t=>t.name===name);
   // Prefer an isolated non-ASIO driver switch; never open physical ASIO here.
   const typeCandidates=[];
   for(const preferred of ['DirectSound','Windows Audio (Exclusive Mode)','Windows Audio (Low Latency Mode)']){
    const info=typeInfo(preferred);
    if(info&&preferred!==initial.currentType&&info.outputs.length>0)typeCandidates.push(preferred);
   }
   for(const info of initial.types){
    if(info.asio||info.name===initial.currentType||info.outputs.length===0)continue;
    if(!typeCandidates.includes(info.name))typeCandidates.push(info.name);
   }
   let applied=false,lastError='';
   for(const candidate of typeCandidates){
    await app1.edit('#native-config-audio-type',candidate);
    await delay(50);
    const controlsAfterType=await readControls(app1);
    const type=typeInfo(candidate);
    const outputs=type.outputs.filter(name=>name);
    const inputs=type.inputs.filter(name=>name);
    const outputChoice=outputs.find(name=>name!==initial.setup.outputDeviceName)||controlsAfterType.output.options.find(name=>name!==initial.setup.outputDeviceName)||outputs[0]||controlsAfterType.output.options[0];
    if(!outputChoice)continue;
    const inputChoice=inputs.includes(initial.setup.inputDeviceName)?initial.setup.inputDeviceName:(inputs[0]||controlsAfterType.input.options[0]||'');
    const fields={type:candidate,output:outputChoice};
    if(inputChoice)fields.input=inputChoice;
    if(controlsAfterType.rate.options.includes(String(initial.currentRate)))fields.rate=String(initial.currentRate);
    else if(controlsAfterType.rate.options[0])fields.rate=controlsAfterType.rate.options[0];
    if(controlsAfterType.buffer.options.includes(String(initial.currentBufferSize)))fields.buffer=String(initial.currentBufferSize);
    else if(controlsAfterType.buffer.options[0])fields.buffer=controlsAfterType.buffer.options[0];
    const attempt=await applyVisibleAudio(app1,fields,'driver '+candidate);
    if(attempt.ok&&attempt.audio.currentType===candidate&&attempt.audio.deviceOpen){
     applied=true;
     changed.type=true;changed.output=outputChoice!==initial.setup.outputDeviceName;changed.input=inputChoice!==initial.setup.inputDeviceName;
     break;
    }
    lastError=attempt.status;
   }
   assert(applied,'visible Config changes a supported non-ASIO driver/device selection: '+lastError);
   // Refresh controls from the newly opened driver, then change every
   // supported device/rate/buffer dimension that offers an alternative.
   await delay(100);
   controls=await readControls(app1);
   let cfg=await readCfg();
   const altOutput=controls.output.options.find(v=>v!==cfg.setup.outputDeviceName&&v!==initial.setup.outputDeviceName)
     ||controls.output.options.find(v=>v!==cfg.setup.outputDeviceName);
   if(altOutput){
    const attempt=await applyVisibleAudio(app1,{output:altOutput},'output '+altOutput);
    assert(attempt.ok&&attempt.audio.deviceOpen&&attempt.audio.setup.outputDeviceName===altOutput,'visible Config changes output device: '+attempt.status);
    changed.output=true;cfg=attempt.audio;
    controls=await readControls(app1);
   }
   const altInput=controls.input.options.find(v=>v!==cfg.setup.inputDeviceName&&v!==initial.setup.inputDeviceName)
     ||controls.input.options.find(v=>v!==cfg.setup.inputDeviceName);
   if(altInput){
    const attempt=await applyVisibleAudio(app1,{input:altInput},'input '+altInput);
    if(attempt.ok&&attempt.audio.deviceOpen&&attempt.audio.setup.inputDeviceName===altInput){changed.input=true;cfg=attempt.audio;controls=await readControls(app1);}
   }
   const altRate=controls.rate.options.find(v=>Number(v)!==Number(cfg.currentRate)&&Number(v)!==Number(cfg.setup.sampleRate));
   if(altRate){
    const attempt=await applyVisibleAudio(app1,{rate:altRate},'rate '+altRate);
    assert(attempt.ok&&attempt.audio.deviceOpen,'visible Config changes sample rate: '+attempt.status);
    changed.rate=true;cfg=attempt.audio;controls=await readControls(app1);
   }
   const bufferDiffers=v=>Number(v)!==Number(cfg.currentBufferSize)&&Number(v)!==Number(cfg.setup.bufferSize);
   const altBuffer=(controls.buffer.options.includes('192')&&bufferDiffers('192'))
     ?'192':controls.buffer.options.find(bufferDiffers);
   if(altBuffer){
    const attempt=await applyVisibleAudio(app1,{buffer:altBuffer},'buffer '+altBuffer);
    assert(attempt.ok&&attempt.audio.deviceOpen,'visible Config changes buffer size: '+attempt.status);
    changed.buffer=true;cfg=attempt.audio;controls=await readControls(app1);
   }
   finalAudio={type:cfg.currentType,output:cfg.setup.outputDeviceName,input:cfg.setup.inputDeviceName,rate:Number(cfg.currentRate),buffer:Number(cfg.currentBufferSize),setupRate:Number(cfg.setup.sampleRate),setupBuffer:Number(cfg.setup.bufferSize)};
   assert(changed.type&&changed.output,'changed non-ASIO driver and output device are supported and accepted: '+JSON.stringify(changed));
   // When alternatives exist (DirectSound/Windows Audio provide them), demand
   // they were actually changed through the visible controls too.
   const availableRateAlt=controls.rate.options.some(v=>Number(v)!==Number(finalAudio.rate));
   const availableBufferAlt=controls.buffer.options.some(v=>Number(v)!==Number(finalAudio.buffer));
   assert(!availableRateAlt||changed.rate,'supported sample-rate alternative changed when offered');
   assert(!availableBufferAlt||changed.buffer,'supported buffer-size alternative changed when offered');
   assert(finalAudio.setupRate===finalAudio.rate&&finalAudio.setupBuffer===finalAudio.buffer,'final visible audio selection matches negotiated setup');
   // Visible Config persistent plugin folders, recursive metadata-only scan and cancel.
   await app1.evaluate(`document.getElementById('native-config-extra').scrollIntoView({behavior:'instant',block:'start'})`);
   await app1.edit('#native-config-plugin-path',fixtureRoot,'input');
   await app1.evaluate(`document.getElementById('native-config-plugin-add').click()`);
   await app1.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'getPaths'});return r.ok&&r.folders.some(p=>p.replace(/\\\\/g,'/').toLowerCase()===${JSON.stringify(fixtureRoot.replace(/\\/g,'/').toLowerCase())})&&[...document.querySelectorAll('#native-config-plugin-list .native-plugin-row')].some(row=>row.textContent.includes('config scan root with spaces'));})()`,'visible Config adds persistent plugin scan folder');
   const scanSerial=await app1.request({operation:'pluginLibrary',action:'getPaths'});
   const beforeSerial=Number(scanSerial.scanState?.serial??0);
   await app1.evaluate(`document.getElementById('native-config-plugin-scan').click()`);
   await app1.wait(`document.getElementById('native-config-plugin-status').textContent.includes('Scan complete')`,'visible Config SCAN FOLDERS completes');
   await app1.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'scanResult'});return r.ok&&!r.scanState.active&&Number(r.scanState.completedSerial)>${beforeSerial}&&Number(r.completedSerial||r.scanState.completedSerial)>${beforeSerial};})()`,'visible Config scan result service');
   const result=await app1.request({operation:'pluginLibrary',action:'scanResult'});
   const found=result.plugins||[];
   assert(found.some(p=>p.name==='Config Nested LV2'&&p.format==='LV2'&&p.identifier==='http://aion.invalid/config/nested'),'visible Config scan discovers nested LV2 metadata fixture: '+JSON.stringify(found));
   assert(found.some(p=>p.name==='Config Nested VST3'&&p.format==='VST3'&&String(p.identifier).toLowerCase().includes('nested.vst3')),'visible Config scan discovers nested VST3 metadata fixture: '+JSON.stringify(found));
   assert(found.length===2,'visible Config recursive scan returns both metadata fixtures: '+JSON.stringify(found));
   assert(await app1.evaluate(`document.getElementById('native-config-plugin-status').textContent.includes('2 plugins discovered')`),'visible Config status reports discovered fixture count');
   // Visible Config CANCEL SCAN on a slow harmless folder.
   await app1.edit('#native-config-plugin-path',slowRoot,'input');
   await app1.evaluate(`document.getElementById('native-config-plugin-add').click()`);
   await app1.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'getPaths'});return r.ok&&r.folders.some(p=>p.toLowerCase().includes('slow scan root'));})()`,'visible Config adds slow scan folder');
   await app1.evaluate(`document.getElementById('native-config-plugin-scan').click()`);
   await app1.wait(`!document.getElementById('native-config-plugin-cancel').disabled`,'visible Config CANCEL SCAN enabled while scan active',400);
   await app1.evaluate(`document.getElementById('native-config-plugin-cancel').click()`);
   await app1.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'scanResult'});const s=document.getElementById('native-config-plugin-status').textContent.toLowerCase();return r.ok&&!r.scanState.active&&s.includes('cancel');})()`,'visible Config CANCEL SCAN reports cancellation',600);
   const cancelled=await app1.request({operation:'pluginLibrary',action:'scanResult'});
   assert(cancelled.status.toLowerCase().includes('cancel')&&!cancelled.scanState.active,'Cancelled scan leaves honest cancelled state: '+JSON.stringify({status:cancelled.status,state:cancelled.scanState}));
   // Remove the slow folder again; the metadata fixture folder stays persisted.
   await app1.evaluate(`(()=>{const row=[...document.querySelectorAll('#native-config-plugin-list .native-plugin-row')].find(r=>r.textContent.includes('slow scan root'));if(!row)throw Error('missing slow scan row');row.querySelector('button').click();})()`);
   await app1.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'getPaths'});return r.ok&&r.folders.length===1&&r.folders[0].replace(/\\\\/g,'/').toLowerCase()===${JSON.stringify(fixtureRoot.replace(/\\/g,'/').toLowerCase())};})()`,'visible Config removes slow scan folder');
   // Wait for JUCE PropertiesFile persistence of the final audio selection.
   let persisted=false;
   for(let n=0;n<160;n++){
    const files=fs.existsSync(settings)?fs.readdirSync(settings):[];
    for(const name of files){
     try{
      const text=fs.readFileSync(path.join(settings,name),'utf8');
      if(text.includes('audioSetup')&&text.includes('deviceType="'+finalAudio.type+'"')
         &&text.includes('audioDeviceRate="'+finalAudio.setupRate)
         &&text.includes('audioDeviceBufferSize="'+finalAudio.setupBuffer+'"')){
       persisted=true;break;
      }
     }catch{}
    }
    if(persisted)break;
    await delay(100);
   }
   assert(persisted,'visible audio selection persisted to isolated Standalone settings: '+JSON.stringify({finalAudio,files:fs.existsSync(settings)?fs.readdirSync(settings):[]}));
   const folderFile=fs.readFileSync(path.join(settings,'plugin-scan-folders.json'),'utf8');
   assert(folderFile.toLowerCase().includes(path.basename(fixtureRoot).toLowerCase()),'visible plugin scan folder persisted to isolated settings');
   // ASIO build information is reported; no physical ASIO device is opened.
   assert(initial.asioEnabled===true&&Array.isArray(initial.types.find(t=>t.asio)?.outputs),'ASIO build support and driver enumeration reported');
  } finally {
   await app1.close();
  }
  // Process 2: same isolated settings directory, fresh process/profile/CLI.
  let app2=await launch('p2');
  try{
   await waitAppReady(app2,'process 2');
   const restored=await app2.request({operation:'audioConfig',action:'get'});
   assert(restored.ok&&restored.audioConfig.standalone&&restored.audioConfig.deviceOpen,'restarted Standalone opens audio device');
   const a=restored.audioConfig;
   assert(a.currentType===finalAudio.type,'restart preserves selected driver: '+JSON.stringify({got:a.currentType,want:finalAudio.type}));
   assert(a.setup.outputDeviceName===finalAudio.output&&a.setup.inputDeviceName===finalAudio.input,'restart preserves selected output/input devices: '+JSON.stringify({got:a.setup,want:finalAudio}));
   assert(Number(a.currentRate)===finalAudio.rate&&Number(a.currentBufferSize)===finalAudio.buffer,'restart preserves negotiated rate/buffer: '+JSON.stringify({got:{rate:a.currentRate,buffer:a.currentBufferSize},want:finalAudio}));
   assert(Number(a.setup.sampleRate)===finalAudio.setupRate&&Number(a.setup.bufferSize)===finalAudio.setupBuffer,'restart preserves saved setup rate/buffer: '+JSON.stringify({got:a.setup,want:finalAudio}));
   await app2.wait(`(()=>{const get=id=>document.getElementById(id);const s=get('native-config-audio-status').textContent;return get('native-config-audio-type').value===${JSON.stringify(finalAudio.type)}&&get('native-config-audio-output').value===${JSON.stringify(finalAudio.output)}&&get('native-config-audio-input').value===${JSON.stringify(finalAudio.input)}&&s.includes(${JSON.stringify(finalAudio.type)})&&s.includes(${JSON.stringify(String(Math.round(finalAudio.rate))+' Hz')})&&s.includes(${JSON.stringify(String(finalAudio.buffer)+' samples')});})()`,'visible Config reflects restored audio selection');
   await app2.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'getPaths'});return r.ok&&r.folders.length===1&&r.folders[0].replace(/\\\\/g,'/').toLowerCase()===${JSON.stringify(fixtureRoot.replace(/\\/g,'/').toLowerCase())}&&[...document.querySelectorAll('#native-config-plugin-list .native-plugin-row')].some(row=>row.textContent.includes('config scan root with spaces'));})()`,'restart preserves visible persistent plugin scan folder');
   // Scan folders again after restart through visible Config SCAN FOLDERS.
   await app2.evaluate(`document.getElementById('native-config-plugin-scan').click()`);
   await app2.wait(`document.getElementById('native-config-plugin-status').textContent.includes('Scan complete')`,'restarted visible Config SCAN FOLDERS completes');
   await app2.wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'scanResult'});return r.ok&&!r.scanState.active&&(r.plugins||[]).some(p=>p.name==='Config Nested LV2')&&(r.plugins||[]).some(p=>p.name==='Config Nested VST3');})()`,'restarted visible Config scan discovers persisted fixtures');
   // Completed Config folder scan hands its authoritative discoveries to the
   // existing Inputs & Plugins scan-results list and ADD control, with no second scan.
   await app2.wait(`(()=>{const rows=[...document.querySelectorAll('#native-plugin-scan-results .native-plugin-scan-row')];const status=document.getElementById('native-plugins-status')?.textContent||'';return rows.length===2&&rows.some(r=>r.textContent.includes('Config Nested LV2'))&&rows.some(r=>r.textContent.includes('Config Nested VST3'))&&rows.every(r=>{const b=r.querySelector('button');return b&&b.textContent==='ADD'&&!b.disabled;})&&status.includes('Scan complete')&&status.includes('2 plugins');})()`,'restarted Config scan results hand off to Inputs & Plugins scan-results list');
   await app2.edit('#native-plugin-add-reference','cfg1','input');
   await app2.evaluate(`(()=>{const row=[...document.querySelectorAll('#native-plugin-scan-results .native-plugin-scan-row')].find(r=>r.textContent.includes('Config Nested LV2'));if(!row)throw Error('Missing handed-off Config scan row');row.querySelector('button').click();})()`);
   await app2.wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return s.pluginLibrary.entries.some(e=>e.reference==='CFG1'&&e.instrument&&e.format==='LV2');})()`,'handed-off Config scan ADD creates library entry through existing control');
   console.log('PASS: visible Standalone Config changed supported non-ASIO driver/output/input/rate/buffer selection ('+JSON.stringify(finalAudio)+'), rejected unavailable devices honestly, persisted audio and recursive VST3/LV2 scan folders across a real process restart, and visible SCAN FOLDERS/CANCEL; ASIO build flags reported, physical ASIO hardware not opened or tested');
  } finally {
   await app2.close();
  }
 } finally {
  try{activeSocket?.close();}catch{}
  if(activeChild)killTree(activeChild);
  await delay(400);
  for(let attempt=0;attempt<8;attempt++){
   try{fs.rmSync(base,{recursive:true,force:true});break;}catch{await delay(200);}
  }
 }
})().catch(e=>{console.error(e);process.exitCode=1;});
