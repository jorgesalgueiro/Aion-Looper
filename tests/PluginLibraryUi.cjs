// Actual WebView2 regression for the unified Inputs & Plugins workspace.
// Uses real LV2 metadata fixtures (no plugin binary is loaded) to exercise
// scan/add/rename/remove and distinct instrument/effect states, plus sub-tab
// switching that preserves existing InputId 0 controls, listeners and audio.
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
 const call=(method,params={})=>new Promise((resolve,reject)=>{const seq=++id,timer=setTimeout(()=>{pending.delete(seq);reject(Error('CDP timeout '+method));},20000);pending.set(seq,reply=>{clearTimeout(timer);pending.delete(seq);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});ws.send(JSON.stringify({id:seq,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 const wait=async(expression,label,attempts=240)=>{for(let n=0;n<attempts;n++){if(await evaluate(expression))return;await delay(50);}throw Error('Timed out: '+label);};
 const snapshot=()=>evaluate(`AionNative.request({operation:'snapshot'})`);
 const edit=async(selector,value,event='change')=>evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.focus();e.value=${JSON.stringify(value)};e.dispatchEvent(new Event(${JSON.stringify(event)},{bubbles:true}));return e.value;})()`);
 const fixtureRoot=path.resolve(__dirname,'../build/plugin-library-ui-'+Date.now());
 const writeLv2=(bundle,uri,name,instrument)=>{
  fs.mkdirSync(bundle,{recursive:true});
  fs.writeFileSync(path.join(bundle,'manifest.ttl'),
   '@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n'+
   '@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .\n\n'+
   '<'+uri+'>\n    a lv2:Plugin ;\n    lv2:binary <aion-test.so> ;\n    rdfs:seeAlso <plugin.ttl> .\n','utf8');
  fs.writeFileSync(path.join(bundle,'plugin.ttl'),
   '@prefix lv2: <http://lv2plug.in/ns/lv2core#> .\n'+
   '@prefix doap: <http://usefulinc.com/ns/doap#> .\n\n'+
   '<'+uri+'>\n    a lv2:Plugin'+(instrument?', lv2:GeneratorPlugin':'')+' ;\n'+
   '    doap:name "'+name+'" ;\n'+
   '    lv2:port [\n        a lv2:AudioPort, lv2:OutputPort ;\n        lv2:index 0 ;\n        lv2:symbol "out_l" ;\n        lv2:name "Out L" ;\n    ], [\n        a lv2:AudioPort, lv2:OutputPort ;\n        lv2:index 1 ;\n        lv2:symbol "out_r" ;\n        lv2:name "Out R" ;\n    ] .\n','utf8');
 };
 try{
  await wait(`typeof window.AionNative?.request==='function'&&!!document.getElementById('native-plugin-scan')&&!!document.getElementById('ws-inputs-plugins')`,'Inputs & Plugins workspace mounted');
  const initial=await snapshot();
  assert(initial.ok&&Array.isArray(initial.pluginLibrary?.entries),'snapshot exposes the plugin library');
  assert.equal(await evaluate(`document.querySelectorAll('.main-tab-btn').length`),5,'one additional Inputs & Plugins main workspace tab');
  assert.equal(await evaluate(`document.querySelectorAll('.main-tab-btn')[4]?.textContent.trim()`),'INPUTS & PLUGINS','Inputs & Plugins tab label');
  const originalTrim=initial.mixer.inputs[0].trim;
  const originalSource=initial.mixer.inputs[0].sourceMode;
  const preexisting=initial.pluginLibrary.entries.map(entry=>Number(entry.key));
  // Open the workspace and verify the existing InputId 0 strip moved intact.
  await evaluate(`document.querySelectorAll('.main-tab-btn')[4].click()`);
  await wait(`document.getElementById('ws-inputs-plugins')?.classList.contains('active')&&document.getElementById('native-inputs-panel')?.classList.contains('active')`,'Inputs subtab active');
  const moved=await evaluate(`(()=>{const panel=document.getElementById('native-inputs-panel'),strip=document.getElementById('inputTracksContainer');const ids=['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo','native-monitor-level','native-monitor','native-input-meter','native-input-fx-open','native-input-fx-chain','native-input-chain-preset','native-input-fx-preset','native-input-fx-links'];return {inside:!!panel?.querySelector('#mod-input #inputTracksContainer'),ids:ids.every(id=>!!panel?.querySelector('#'+id)),unique:ids.every(id=>document.querySelectorAll('#'+id).length===1),visible:panel.getBoundingClientRect().height>0&&strip.getBoundingClientRect().height>0};})()`);
  assert(moved.inside&&moved.ids&&moved.unique&&moved.visible,'existing InputId 0 strip and FX controls live once inside Inputs subtab: '+JSON.stringify(moved));
  // Edit a real control, switch sub-tabs repeatedly, and verify edit/listeners/audio stay.
  await edit('#native-input-trim',String(originalTrim===0.9?0.8:0.9),'input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return Math.abs(s.mixer.inputs[0].trim-${originalTrim===0.9?0.8:0.9})<1e-6;})()`,'input trim edit reached native owner');
  await evaluate(`window.__aionInputTrimRef=document.getElementById('native-input-trim')`);
  const beforeSwitch=await snapshot();
  for(let cycle=0;cycle<6;cycle++){
   await evaluate(`document.getElementById('native-plugins-tab-btn').click()`);
   await wait(`document.getElementById('native-plugins-panel')?.classList.contains('active')&&!document.getElementById('native-inputs-panel')?.classList.contains('active')`,'Plugins subtab visible');
   await evaluate(`document.getElementById('native-inputs-tab-btn').click()`);
   await wait(`document.getElementById('native-inputs-panel')?.classList.contains('active')`,'Inputs subtab restored');
  }
  const preserved=await evaluate(`(()=>{const trim=document.getElementById('native-input-trim');return {same:trim===window.__aionInputTrimRef,value:Number(trim.value),count:document.querySelectorAll('#native-input-trim').length,fxSame:document.querySelectorAll('#native-input-fx-chain').length};})()`);
  assert(preserved.same&&preserved.count===1&&preserved.fxSame===1,'sub-tab switching keeps the same single strip controls without duplicate handlers/DOM: '+JSON.stringify(preserved));
  assert(Math.abs(preserved.value-(originalTrim===0.9?0.8:0.9))<1e-6,'focused/native edit survives sub-tab switching');
  await delay(350);
  const afterSwitch=await snapshot();
  assert.equal(afterSwitch.generation,beforeSwitch.generation,'sub-tab switching changes no audio generation');
  assert.equal(afterSwitch.mixer.inputs[0].sourceMode,originalSource,'sub-tab switching changes no input routing');
  assert.deepEqual(afterSwitch.tracks.map(t=>[t.state,t.length,t.waveformId]),beforeSwitch.tracks.map(t=>[t.state,t.length,t.waveformId]),'sub-tab switching does not alter loop audio state');
  assert(afterSwitch.audioReady===beforeSwitch.audioReady,'sub-tab switching keeps audio readiness');
  if(beforeSwitch.audioReady)assert(afterSwitch.frame>=beforeSwitch.frame,'audio timeline continues across sub-tab switches');
  await edit('#native-input-trim',String(originalTrim),'input');
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return Math.abs(s.mixer.inputs[0].trim-${originalTrim})<1e-6;})()`,'input trim restored');
  // Real LV2 metadata scan: distinct instrument and effect with references.
  writeLv2(path.join(fixtureRoot,'ui-inst.lv2'),'http://aion.invalid/ui/inst','UI Lib Instrument',true);
  writeLv2(path.join(fixtureRoot,'ui-fx.lv2'),'http://aion.invalid/ui/fx','UI Lib Effect',false);
  await evaluate(`document.getElementById('native-plugins-tab-btn').click()`);
  await wait(`document.getElementById('native-plugins-panel')?.classList.contains('active')`,'Plugins subtab active for scan');
  await edit('#native-plugin-scan-path',fixtureRoot);
  await evaluate(`document.getElementById('native-plugin-scan').click()`);
  await wait(`document.getElementById('native-plugins-status')?.textContent.includes('Scan complete')&&document.querySelectorAll('#native-plugin-scan-results .native-plugin-scan-row').length===2`,'real LV2 scan results');
  const scanState=await evaluate(`(()=>[...document.querySelectorAll('#native-plugin-scan-results .native-plugin-scan-row')].map(row=>({type:row.dataset.type,format:row.dataset.format,text:row.textContent,add:!!row.querySelector('button')})))()`);
  assert(scanState.some(row=>row.type==='instrument'&&row.format==='LV2'&&row.text.includes('UI Lib Instrument')),'scan lists real instrument');
  assert(scanState.some(row=>row.type==='effect'&&row.format==='LV2'&&row.text.includes('UI Lib Effect')),'scan lists real effect distinctly');
  assert(scanState.every(row=>row.add),'every scan result has an ADD action');
  const addRow=async(name,reference)=>{
   await edit('#native-plugin-add-reference',reference,'input');
   await evaluate(`(()=>{const row=[...document.querySelectorAll('#native-plugin-scan-results .native-plugin-scan-row')].find(r=>r.textContent.includes(${JSON.stringify(name)}));if(!row)throw Error('Missing scan row');row.querySelector('button').click();})()`);
   await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return s.pluginLibrary.entries.some(e=>e.reference===${JSON.stringify(reference.toUpperCase())});})()`,'library entry '+reference);
   const s=await snapshot();
   return s.pluginLibrary.entries.find(e=>e.reference===reference.toUpperCase());
  };
  const instEntry=await addRow('UI Lib Instrument','c1');
  assert(instEntry.instrument&&instEntry.type==='instrument'&&instEntry.status==='ready'&&instEntry.key>0,'instrument library entry ready and typed: '+JSON.stringify(instEntry));
  const fxEntry=await addRow('UI Lib Effect','fx1');
  assert(!fxEntry.instrument&&fxEntry.type==='effect'&&fxEntry.status==='ready'&&fxEntry.key!==instEntry.key,'effect library entry distinct from instrument');
  await wait(`document.getElementById('native-plugin-row-${instEntry.key}')?.dataset.type==='instrument'&&document.getElementById('native-plugin-row-${fxEntry.key}')?.dataset.type==='effect'`,'library rows rendered with types');
  const rowState=await evaluate(`(()=>{const read=key=>{const row=document.getElementById('native-plugin-row-'+key),status=document.getElementById('native-plugin-entry-status-'+key),open=document.getElementById('native-plugin-open-'+key),bypass=document.getElementById('native-plugin-bypass-'+key),unload=document.getElementById('native-plugin-unload-'+key);return {text:row?.textContent,status:status?.textContent,statusValue:row?.dataset.status,openDisabled:!!open?.disabled,openTitle:open?.title||'',openLabel:open?.getAttribute('aria-label')||'',bypassHidden:!!bypass?.hidden,bypassDisabled:!!bypass?.disabled,unloadHidden:!!unload?.hidden,unloadDisabled:!!unload?.disabled,ref:document.getElementById('native-plugin-reference-'+key)?.value};};return {inst:read(${instEntry.key}),fx:read(${fxEntry.key})};})()`);
  assert(rowState.inst.ref==='C1'&&rowState.inst.status==='READY'&&!rowState.inst.openDisabled&&rowState.inst.bypassHidden&&rowState.inst.unloadHidden,'instrument row shows reference/name/format/type/status and enabled OPEN with no effect controls: '+JSON.stringify(rowState));
  assert(rowState.fx.ref==='FX1'&&rowState.fx.status==='READY'&&!rowState.fx.openDisabled&&rowState.fx.openTitle.includes('effect insert')&&!rowState.fx.bypassHidden&&rowState.fx.bypassDisabled&&!rowState.fx.unloadHidden&&rowState.fx.unloadDisabled,'effect row enables OPEN and exposes disabled bypass/unload until loaded: '+JSON.stringify(rowState));
  // Rename preserves stable key/identity; invalid rename rolls back the field.
  await edit(`#native-plugin-reference-${instEntry.key}`,'syn1','input');
  await evaluate(`document.getElementById('native-plugin-rename-${instEntry.key}').click()`);
  await wait(`document.getElementById('native-plugin-reference-${instEntry.key}')?.value==='SYN1'`,'renamed reference canonicalized');
  let renamed=await snapshot();
  const renamedEntry=renamed.pluginLibrary.entries.find(e=>e.key===instEntry.key);
  assert(renamedEntry&&renamedEntry.reference==='SYN1'&&renamedEntry.identifier===instEntry.identifier&&renamedEntry.uniqueId===instEntry.uniqueId&&renamedEntry.status==='ready','rename keeps stable key and verified identity');
  await edit(`#native-plugin-reference-${instEntry.key}`,'1bad','input');
  await evaluate(`document.getElementById('native-plugin-rename-${instEntry.key}').click()`);
  await wait(`document.getElementById('native-plugin-reference-${instEntry.key}')?.value==='SYN1'&&document.getElementById('native-plugins-status')?.textContent.includes('Invalid plugin reference')`,'invalid rename rejected and field restored');
  renamed=await snapshot();
  assert(renamed.pluginLibrary.entries.find(e=>e.key===instEntry.key).reference==='SYN1','rejected rename leaves native library unchanged');
  // OPEN instrument uses the real hosted load path. This metadata-only fixture
  // has no binary, so it must fail honestly (no fake availability or selection).
  const beforeOpen=await snapshot();
  await evaluate(`document.getElementById('native-plugin-open-${instEntry.key}').click()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const e=s.pluginLibrary.entries.find(x=>x.key===${instEntry.key});return e?.status==='failed'&&!!e.error;})()`,'missing binary open fails honestly');
  const afterOpen=await snapshot();
  assert(!afterOpen.hostedInstrument.selected,'failed open never fakes hosted instrument selection');
  assert.equal(afterOpen.mixer.inputs[0].sourceMode,beforeOpen.mixer.inputs[0].sourceMode,'failed open preserves input source mode');
  assert.equal(afterOpen.generation,beforeOpen.generation,'failed open preserves audio generation');
  await wait(`document.getElementById('native-plugin-row-${instEntry.key}')?.dataset.status==='failed'&&document.getElementById('native-plugin-entry-status-${instEntry.key}')?.textContent==='FAILED'`,'failed status displayed honestly');
  // Effect OPEN uses the real hosted effect insert path. This metadata-only
  // fixture has no binary, so it must fail honestly with no insert/source trick.
  const beforeEffectOpen=await snapshot();
  await evaluate(`document.getElementById('native-plugin-open-${fxEntry.key}').click()`);
  await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});const e=s.pluginLibrary.entries.find(x=>x.key===${fxEntry.key});return e?.status==='failed'&&!!e.error;})()`,'missing effect binary open fails honestly');
  const afterEffectOpen=await snapshot();
  assert(!afterEffectOpen.hostedEffect?.selected,'failed effect open never fakes a loaded insert');
  assert(!afterEffectOpen.hostedInstrument?.selected,'failed effect open never selects the instrument path');
  assert.equal(afterEffectOpen.generation,beforeEffectOpen.generation,'failed effect open preserves audio generation');
  assert.equal(afterEffectOpen.mixer.inputs[0].sourceMode,beforeEffectOpen.mixer.inputs[0].sourceMode,'failed effect open preserves input source');
  await wait(`document.getElementById('native-plugin-row-${fxEntry.key}')?.dataset.status==='failed'&&document.getElementById('native-plugin-entry-status-${fxEntry.key}')?.textContent==='FAILED'&&document.getElementById('native-plugin-bypass-${fxEntry.key}')?.disabled&&document.getElementById('native-plugin-unload-${fxEntry.key}')?.disabled`,'failed effect row keeps bypass/unload disabled honestly');
  // Remove entries through real buttons, leaving the shared library clean.
  for(const key of [fxEntry.key,instEntry.key]){
   await evaluate(`document.getElementById('native-plugin-remove-${key}').click()`);
   await wait(`(async()=>{const s=await AionNative.request({operation:'snapshot'});return !s.pluginLibrary.entries.some(e=>e.key===${key});})()`,'library entry '+key+' removed');
  }
  const finalState=await snapshot();
  assert.deepEqual(finalState.pluginLibrary.entries.map(e=>Number(e.key)),preexisting,'UI test removes only its own library entries');
  // CONFIG workspace: read-only audio-device state and persistent multiple
  // plugin scan folders with real add/remove through the visible controls.
  const configState=await evaluate(`(()=>{const status=document.getElementById('native-config-audio-status')?.textContent||'',type=document.getElementById('native-config-audio-type'),apply=document.getElementById('native-config-audio-apply'),restart=document.getElementById('native-config-audio-restart');return {panel:!!document.getElementById('native-config-extra'),status,typeOptions:type?type.options.length:0,typeDisabled:!!type?.disabled,applyDisabled:!!apply?.disabled,restartDisabled:!!restart?.disabled,path:!!document.getElementById('native-config-plugin-path'),add:!!document.getElementById('native-config-plugin-add'),browse:!!document.getElementById('native-config-plugin-browse'),scan:!!document.getElementById('native-config-plugin-scan'),cancel:!!document.getElementById('native-config-plugin-cancel')};})()`);
  assert(configState.panel&&configState.path&&configState.add&&configState.browse&&configState.scan&&configState.cancel,'Config exposes audio device and persistent multi-folder plugin controls');
  await wait(`document.getElementById('native-config-audio-status')?.textContent.includes('ASIO enabled in build')&&document.getElementById('native-config-audio-type')?.options.length>0`,'Config audio device state populated from Standalone');
  const configAudio=await evaluate(`AionNative.request({operation:'audioConfig',action:'get'})`);
  assert(configAudio.ok&&configAudio.audioConfig?.standalone&&configAudio.audioConfig.asioEnabled===true&&Array.isArray(configAudio.audioConfig.types)&&Array.isArray(configAudio.audioConfig.types.find(t=>t.asio)?.outputs),'Standalone audioConfig reports ASIO-enabled build and device type enumeration');
  const audioBefore=await evaluate(`AionNative.request({operation:'audioConfig',action:'get'})`);
  const configControlState=await evaluate(`(()=>{const get=id=>document.getElementById(id);return {type:get('native-config-audio-type').value,output:get('native-config-audio-output').value,input:get('native-config-audio-input').value,rate:get('native-config-audio-rate').value,buffer:get('native-config-audio-buffer').value,applyDisabled:!!get('native-config-audio-apply').disabled,restartDisabled:!!get('native-config-audio-restart').disabled};})()`);
  assert(configControlState.type&&configControlState.output&&!configControlState.applyDisabled&&!configControlState.restartDisabled,'Config audio controls show populated driver/devices and enabled actions: '+JSON.stringify(configControlState));
  const invalidAudio=await evaluate(`AionNative.request({operation:'audioConfig',action:'set',type:'Bogus Driver'})`);
  assert(!invalidAudio.ok&&invalidAudio.error.includes('unavailable')&&invalidAudio.audioConfig.currentType===audioBefore.audioConfig.currentType&&invalidAudio.audioConfig.deviceOpen===true,'unavailable audio driver is rejected without changing live device state');
  await evaluate(`document.getElementById('native-config-audio-apply').click()`);
  await wait(`document.getElementById('native-config-audio-status')?.textContent.includes('Audio settings saved')&&!document.getElementById('native-config-audio-apply').disabled`,'Config audio Apply persists current selection');
  const audioApplied=await evaluate(`AionNative.request({operation:'audioConfig',action:'get'})`);
  assert(audioApplied.ok&&audioApplied.audioConfig.deviceOpen&&audioApplied.audioConfig.currentType===audioBefore.audioConfig.currentType&&Math.abs(Number(audioApplied.audioConfig.currentRate)-Number(audioBefore.audioConfig.currentRate))<1e-6&&Number(audioApplied.audioConfig.currentBufferSize)===Number(audioBefore.audioConfig.currentBufferSize),'Config audio Apply preserves selected driver/rate/buffer');
  await evaluate(`document.getElementById('native-config-audio-restart').click()`);
  await wait(`document.getElementById('native-config-audio-status')?.textContent.includes('Audio device restarted')&&!document.getElementById('native-config-audio-restart').disabled`,'Config audio Restart succeeds through visible control');
  const audioRestarted=await evaluate(`AionNative.request({operation:'audioConfig',action:'get'})`);
  assert(audioRestarted.ok&&audioRestarted.audioConfig.deviceOpen&&audioRestarted.audioConfig.currentType===audioBefore.audioConfig.currentType,'Config audio Restart reopens the same device');
  const beforeConfigPaths=await evaluate(`AionNative.request({operation:'pluginLibrary',action:'getPaths'})`);
  assert(beforeConfigPaths.ok&&Array.isArray(beforeConfigPaths.folders),'Config reads persistent plugin scan folders');
  const configFixtureRoot=path.join(fixtureRoot,'config scan root '+String.fromCharCode(252)+' spaces');
  fs.mkdirSync(configFixtureRoot,{recursive:true});
  await edit('#native-config-plugin-path',configFixtureRoot);
  await evaluate(`document.getElementById('native-config-plugin-add').click()`);
  await wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'getPaths'});return r.folders.some(p=>p.replace(/\\\\/g,'/').toLowerCase()===${JSON.stringify(configFixtureRoot.replace(/\\/g,'/').toLowerCase())});})()`,'Config adds persistent plugin scan folder');
  await wait(`[...document.querySelectorAll('#native-config-plugin-list .native-plugin-row')].some(row=>row.textContent.includes('config scan root'))`,'Config renders persistent plugin scan folder row');
  await evaluate(`document.querySelector('#native-config-plugin-list .native-plugin-row button').click()`);
  await wait(`(async()=>{const r=await AionNative.request({operation:'pluginLibrary',action:'getPaths'});return !r.folders.some(p=>p.toLowerCase().includes('config scan root'));})()`,'Config removes persistent plugin scan folder');
  console.log('PASS: actual WebView2 Inputs & Plugins workspace preserves InputId 0 strips/FX/audio across sub-tabs and runs real LV2 library scan/add/rename/remove with distinct honest instrument/effect OPEN and bypass/unload control handling; Config shows ASIO state and adds/removes persistent scan folders');
 }finally{
  try{fs.rmSync(fixtureRoot,{recursive:true,force:true});}catch{}
  ws.close();
 }
})().catch(e=>{console.error(e);process.exitCode=1;});
