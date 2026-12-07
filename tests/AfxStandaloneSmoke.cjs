// SPDX-License-Identifier: AGPL-3.0-only
// Real WebView2 + external CLI bridge smoke for file-defined effects. Native
// processor tests own PCM; this proves the generated panel, per-track ownership,
// host reload and CLI parity through the actual production editor.
const assert=require('node:assert/strict'),fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const {execFileSync}=require('node:child_process');
const repo=path.resolve(__dirname,'..');
const pause=ms=>new Promise(r=>setTimeout(r,ms));
let socket;
(async()=>{
 let page;
 for(let n=0;n<100&&!page;++n){
  try {const pages=await(await fetch('http://127.0.0.1:9234/json')).json();page=pages.find(p=>p.type==='page'&&p.url.includes('juce.backend'));} catch {}
  if(!page)await pause(150);
 }
 assert(page,'owned Standalone WebView');
 socket=new WebSocket(page.webSocketDebuggerUrl);
 await new Promise((resolve,reject)=>{socket.addEventListener('open',resolve,{once:true});socket.addEventListener('error',reject,{once:true});});
 let next=0;const waiting=new Map();
 socket.addEventListener('message',event=>{const reply=JSON.parse(event.data);waiting.get(reply.id)?.(reply);});
 const call=(method,params={})=>new Promise((resolve,reject)=>{
  const id=++next,timer=setTimeout(()=>{waiting.delete(id);reject(Error('CDP timeout: '+method+' '+String(params.expression||'').slice(0,160)));},15000);
  waiting.set(id,result=>{clearTimeout(timer);waiting.delete(id);result.error?reject(Error(JSON.stringify(result.error))):resolve(result.result);});
  socket.send(JSON.stringify({id,method,params}));
 });
 const evaluate=async expression=>{
  const value=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});
  assert(!value.exceptionDetails,JSON.stringify(value.exceptionDetails));return value.result.value;
 };
 const rpc=object=>evaluate(`AionNative.request(${JSON.stringify(object)})`);
 const cli=(...args)=>JSON.parse(execFileSync(process.env.AION_CLI_PYTHON,
  [path.resolve(__dirname,'../tools/aion.py'),'--root',process.env.AION_CLI_DIR,...args],{encoding:'utf8',timeout:15000}));
 const key=async(key,code,vk)=>{
  await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk});
  await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk});
 };
 const click=async selector=>{
  // Layout coordinates immediately after scrollIntoView can precede the
  // compositor's rendered viewport. Measure only after the scroll has painted.
  let rect;
  for(let n=0;n<20;++n){
   rect=await evaluate(`(async()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});await new Promise(resolve=>window.requestAnimationFrame(()=>window.requestAnimationFrame(resolve)));const r=e.getBoundingClientRect(),x=r.x+r.width/2,y=r.y+r.height/2;await new Promise(resolve=>window.requestAnimationFrame(resolve));const next=e.getBoundingClientRect();return {x:next.x+next.width/2,y:next.y+next.height/2,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(next.x+next.width/2,next.y+next.height/2))&&Math.abs(next.x+next.width/2-x)<0.5&&Math.abs(next.y+next.height/2-y)<0.5};})()`);
   if(!rect.disabled&&rect.hit)break;
  }
  assert(!rect.disabled&&rect.hit,selector+' blocked '+JSON.stringify(rect));
  // Send ordered events before awaiting CDP acknowledgements, so transport
  // latency cannot turn an ordinary click into a held gesture.
  await Promise.all([
   call('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y}),
   call('Input.dispatchMouseEvent',{type:'mousePressed',x:rect.x,y:rect.y,button:'left',clickCount:1}),
   call('Input.dispatchMouseEvent',{type:'mouseReleased',x:rect.x,y:rect.y,button:'left',clickCount:1})
  ]);
 };
 const untilDom=async(predicate,label)=>{for(let n=0;n<200;++n){if(await predicate())return;await pause(50);}assert.fail(label);};
 const untilSnapshot=async(predicate,label)=>{let s;for(let n=0;n<200;++n){s=cli('status');if(predicate(s))return s;await pause(50);}const dom=await evaluate(`({checked:document.getElementById('native-afx-enabled')?.checked,status:document.getElementById('native-afx-status')?.textContent,edits:window.__afxSmokeEdits,events:window.__afxSmokeEvents})`);assert.fail(label+': '+JSON.stringify({afx:s?.afx,value:s?.afxValueStatus,pending:s?.afxPendingValue,last:s?.afxLastValueRequest,dom}));};
 for(let n=0;n<100;++n){if(await evaluate(`typeof window.AionNative?.request==='function'`))break;await pause(100);}
 await call('Runtime.enable');await call('Page.enable');await call('Page.bringToFront');
 const initial=await rpc({operation:'snapshot'});
 assert(initial.ok&&initial.audioReady,'active native Standalone callback');
 // D2.3: the import outcome line exists in the existing FX-bundle area before
 // any imported panel, and no fabricated caption precedes a picker import.
 await untilDom(async()=>await evaluate(`!!document.getElementById('native-afx-import')`),'AFX import outcome line');
 assert.equal(initial.afxImportStage,'none','no fabricated GUI import feedback before a picker import');
 assert.equal(await evaluate(`document.getElementById('native-afx-import').textContent`),'',
  'the import outcome line starts empty');
 assert((await rpc({operation:'setParameter',id:'masterGain',value:0})).ok);
 assert((await rpc({operation:'setParameter',id:'metronomeEnabled',value:0})).ok);
 assert((await rpc({operation:'setParameter',id:'metronomeVolume',value:0})).ok);
 assert.equal(cli('status').generation,initial.generation,'WebView and external CLI share the production processor');
 // Exercise a NONEMPTY feedback stage through the real native snapshot and
 // polling bridge. A fixture-only object or an always-empty line cannot pass.
 console.log('AFX native chooser smoke: opening');
 const choose=await rpc({operation:'afx',action:'choose',enabled:false,generation:initial.generation});
 assert(choose.ok&&choose.picker,'native chooser opens');
 try {
  await untilDom(async()=>await evaluate(`document.getElementById('native-afx-import').textContent==='CHOOSING .AFX FILE...'`),
   'real native choosing stage reaches the import line');
 } finally { console.log('AFX native chooser smoke: cancelling');assert((await rpc({operation:'afx',action:'cancel'})).ok); }
 await untilDom(async()=>await evaluate(`document.getElementById('native-afx-import').textContent==='IMPORT CANCELLED'`),
  'real native cancellation reaches the import line');
 // Navigation retires feedback before the independent CLI negative control.
 await call('Page.reload');
 await untilDom(async()=>await evaluate(`!!document.getElementById('native-afx-import')&&document.getElementById('native-afx-import').textContent===''`),
  'reload retires native import feedback');
 // File route through the CLI: the path is the only payload, the native message
 // thread performs the bounded read and validation. Hostile presentation text is
 // data: it must appear as text and never as markup or executable CSS.
 const file=path.join(os.tmpdir(),'aion-afx-smoke-'+process.pid+'.afx');
 const document={
  id:'release.smoke.gain',name:'Smoke <img src=x onerror=alert(1)> Gain',code:'E',
  nativeBackend:'aion.afx.stereo-gain.v1',processorName:'AfxStereoGainProcessor',
  color:'red;background:url(x)',
  parameters:[{name:'gain',label:'<b>Gain</b>',defaultValue:0.7,min:0,max:2,step:0.05},
   {name:'pan',label:'<img src=y>',defaultValue:0,min:-1,max:1,step:0.01}]};
 fs.writeFileSync(file,JSON.stringify(document),'utf8');
 try {
  const imported=cli('afx','import',file);
  assert(imported.ok&&imported.applied&&imported.status==='ready',JSON.stringify(imported));
  // The editor-free CLI importFile route must keep working and must not fabricate
  // GUI picker feedback: only the native chooser owns this caption.
  const afterCli=await rpc({operation:'snapshot'});
  assert.equal(afterCli.afxImportStage,'none','an editor-free CLI import opens no GUI picker caption');
  assert.equal(await evaluate(`document.getElementById('native-afx-import').textContent`),'',
   'the CLI file route leaves the GUI import outcome line empty');
  const state=await untilSnapshot(s=>Array.isArray(s.afx)&&s.afx.some(e=>e.id===document.id),'imported effect visible');
  const effect=state.afx.find(e=>e.id===document.id);
  assert.equal(effect.letter,'E');
  assert(Math.abs(effect.tracks[0].values.gain-0.7)<1e-6,'file default is the initial value');
  await untilDom(async()=>await evaluate(`!!document.getElementById('native-afx-module')`),'generated AFX panel');
  // Select this exact effect using real keyboard input; the registry is the
  // only catalog and a previous session may already contain another effect.
  const effectIndex=state.afx.findIndex(e=>e.id===document.id);
  await evaluate(`document.getElementById('native-afx-effect').focus()`);
  await key('Home','Home',36);
  for(let n=0;n<effectIndex;++n)await key('ArrowDown','ArrowDown',40);
  await untilDom(async()=>await evaluate(`document.getElementById('native-afx-title').textContent.includes(${JSON.stringify(document.name)})`),
    'imported effect selected in the generated panel');
  // Exactly the descriptors the file declared: names, labels, ranges, steps and
  // the file's default. No hardcoded gain/pan panel.
  const panel=await evaluate(`(()=>{
    const m=document.getElementById('native-afx-module');
    const gain=document.getElementById('native-afx-gain'),pan=document.getElementById('native-afx-pan');
    const label=document.querySelector('label[for="native-afx-gain"]');
    const options=[...document.getElementById('native-afx-effect').options].map(o=>o.value);
    return {controls:m.querySelectorAll('#native-afx-controls input[type=range]').length,
      gainMin:gain.min,gainMax:gain.max,gainStep:gain.step,gainValue:gain.value,
      panMin:pan.min,panMax:pan.max,panStep:pan.step,
      labelText:label?label.textContent:null,
      injected:m.querySelectorAll('img,b,script').length,
      border:m.style.borderColor,
      options};
  })()`);
  assert.equal(panel.controls,2,'one control per accepted descriptor');
  assert.equal(Number(panel.gainMin),0);assert.equal(Number(panel.gainMax),2);
  assert(Math.abs(Number(panel.gainStep)-0.05)<1e-6,'file step reaches the range input');
  assert.equal(Number(panel.panMin),-1);assert.equal(Number(panel.panMax),1);
  assert(Math.abs(Number(panel.panStep)-0.01)<1e-6);
  assert.equal(panel.labelText,'<b>Gain</b>','file label is text content');
  assert.equal(panel.injected,0,'file text never becomes markup');
  assert(!/url|background/i.test(panel.border),'hostile color is not applied as CSS: '+panel.border);
  assert(panel.options.includes(document.id),'registry identity is the selector option');
  const legend=await evaluate(`(()=>{const l=document.getElementById('fxChainLegend');return l?l.textContent:'';})()`);
  assert(legend.includes('Smoke <img'),'registry legend carries the file display name as text');
  assert.equal(await evaluate(`!!document.querySelector('#loop-fx-container-0 input[data-afx-letter="E"]')`),true,
    'per-loop chain toggle generated from the accepted registry');
  // Passive wire diagnostics for any failed real gesture; installing this
  // before the edits leaves the gain-ack -> checkbox-click timing unchanged.
  await evaluate(`(()=>{window.__afxSmokeEdits=[];window.__afxSmokeEvents=[];const backend=window.__JUCE__.backend,original=backend.emitEvent;backend.emitEvent=function(name,data){const request=data?.params?.[0];if(name==='__juce__invoke'&&request?.operation==='afx'&&request.action==='set')window.__afxSmokeEdits.push({track:request.track,enabled:request.enabled,values:request.values,offset:request.offset});return original.call(this,name,data);};for(const type of ['pointerdown','pointerup','click','input','change'])document.addEventListener(type,event=>{if(event.target.id==='native-afx-enabled'){window.__afxSmokeEvents.push({type,checked:event.target.checked,disabled:event.target.disabled});}},true);})()`);
  // Select loop 20 with real keyboard input, then edit the gain with a trusted
  // End key on the range. Only track 19 may change.
  await evaluate(`document.getElementById('native-afx-track').focus()`);
  await key('End','End',35);
  await untilDom(async()=>await evaluate(`document.getElementById('native-afx-track').value==='19'`),'loop 20 selected');
  await evaluate(`document.getElementById('native-afx-gain').focus()`);
  await key('End','End',35);
  const afterEdit=await untilSnapshot(s=>{
    const e=s.afx.find(x=>x.id===document.id);
    return e&&Math.abs(e.tracks[19].values.gain-2)<1e-6;
  },'track 19 gain edit acknowledged');
  const edited=afterEdit.afx.find(e=>e.id===document.id);
  assert(Math.abs(edited.tracks[0].values.gain-0.7)<1e-6,'track 0 keeps its own value');
  assert(Math.abs(edited.tracks[19].values.gain-2)<1e-6,'track 19 holds the edited value');
  // Toggle the exact track's enable state with a trusted pointer click.
  await click('#native-afx-enabled');
  const toggled=await untilSnapshot(s=>{
    const e=s.afx.find(x=>x.id===document.id);
    return e&&e.tracks[19].enabled===false;
  },'track 19 disabled');
  const enabled0=toggled.afx.find(e=>e.id===document.id).tracks[0].enabled;
  assert.equal(enabled0,true,'disabling track 19 leaves track 0 enabled');
  // CLI parity: the same effect and target edited externally must land in the
  // generated panel after its exact acknowledgement.
  // The CLI's default offset is zero: audio can legitimately overtake admission.
  // Retry only an explicit unapplied terminal deadline rejection, never an
  // unconfirmed response. Native deadline-rejection regressions remain intact.
  let external;
  for(let attempt=0;attempt<3;++attempt){
   try{external=cli('afx','set','--id',document.id,'--track','20','--gain','0.25','--off');break;}
   catch(error){let outcome;try{outcome=JSON.parse(String(error.stdout));}catch{}
    if(attempt===2||outcome?.status!=='past_deadline'||outcome.applied!==false||outcome.queued!==false)throw error;
    console.log('Retrying explicit unapplied zero-offset CLI deadline rejection');
   }
  }
  assert(external.ok&&external.applied,JSON.stringify(external));
  await untilDom(async()=>await evaluate(`Math.abs(Number(document.getElementById('native-afx-gain').value)-0.25)<1e-9&&document.getElementById('native-afx-enabled').checked===false`),
    'generated controls follow the CLI edit');
  // Editor reload rebuilds the panel from the native registry, not from page state.
  await call('Page.reload');
  await pause(300);
  await untilDom(async()=>await evaluate(`!!document.getElementById('native-afx-module')`),'panel rebuilt after reload');
  const reloaded=await untilSnapshot(s=>s.afx?.some(e=>e.id===document.id),'registry survives reload');
  const reloadedEffect=reloaded.afx.find(e=>e.id===document.id);
  assert.equal(reloadedEffect.tracks[19].values.gain,0.25);
  assert.equal(reloadedEffect.tracks[19].enabled,false);
  assert.equal(reloadedEffect.color,'red;background:url(x)','file presentation color round-trips as bounded data');
  assert.equal(reloadedEffect.parameters.gain.label,'<b>Gain</b>','file label round-trips as data');
  // Scheduled edit through the raw operation, exact shared receipt.
  const edit=cli('request',JSON.stringify({operation:'afx',action:'set',id:document.id,
   values:{gain:0.45,pan:-0.2},offset:30000,generation:reloaded.generation}));
  assert(edit.ok&&edit.afxStatus==='queued',JSON.stringify(edit));
  const settled=await untilSnapshot(s=>!s.afxPendingValue&&s.afxValueStatus==='ready','scheduled edit receipt');
  const scheduledEffect=settled.afx.find(e=>e.id===document.id);
  assert(Math.abs(scheduledEffect.tracks[0].values.gain-0.45)<1e-6,'legacy unscoped scheduled edit applies');
  const visible=await rpc({operation:'afx',action:'status'});
  assert.equal(visible.afxValueRevision,settled.afxValueRevision,'WebView sees the CLI edit receipt');
  assert(settled.tracks.every(t=>t.state==='empty'),'no recording or transport side effects');
  for(let n=0;n<Number(process.env.AION_AFX_CHECKBOX_STRESS||0);++n){
   await evaluate(`document.getElementById('native-afx-gain').focus()`);
   await key('Home','Home',36);
   await untilSnapshot(s=>s.afx.find(e=>e.id===document.id)?.tracks[0].values.gain===0,'stress gain Home '+n);
   await key('End','End',35);
   await untilSnapshot(s=>s.afx.find(e=>e.id===document.id)?.tracks[0].values.gain===2,'stress gain End '+n);
   await click('#native-afx-enabled');
   await untilSnapshot(s=>s.afx.find(e=>e.id===document.id)?.tracks[0].enabled===false,'stress checkbox off '+n);
   await click('#native-afx-enabled');
   await untilSnapshot(s=>s.afx.find(e=>e.id===document.id)?.tracks[0].enabled===true,'stress checkbox on '+n);
  }
  // D3: the public example drives the second compiled backend through the same
  // CLI import, generated-control and shared-edit path. The panel is regenerated
  // from the native registry; no gain/pan controls are fabricated for it.
  const lowpassPath=path.join(repo,'resources/native/stereo-lowpass.afx');
  const importedLowpass=cli('afx','import',lowpassPath);
  assert(importedLowpass.ok&&importedLowpass.applied&&importedLowpass.status==='ready',JSON.stringify(importedLowpass));
  const lowpassState=await untilSnapshot(s=>s.afx?.some(e=>e.id==='aion.example.stereo-lowpass'),'example low-pass visible');
  const lowpassEffect=lowpassState.afx.find(e=>e.id==='aion.example.stereo-lowpass');
  assert.equal(lowpassEffect.backend,'aion.afx.stereo-lowpass.v1',lowpassEffect);
  assert.equal(lowpassEffect.processor,'AfxStereoLowpassProcessor',lowpassEffect);
  assert.match(lowpassEffect.letter,/^[A-Z]$/,'example low-pass has a chain letter');
  assert.deepEqual(Object.keys(lowpassEffect.parameters).sort(),['cutoff','resonance'],lowpassEffect.parameters);
  const lowpassIndex=lowpassState.afx.findIndex(e=>e.id==='aion.example.stereo-lowpass');
  await evaluate(`document.getElementById('native-afx-effect').focus()`);
  await key('Home','Home',36);
  for(let n=0;n<lowpassIndex;++n)await key('ArrowDown','ArrowDown',40);
  await untilDom(async()=>await evaluate(`document.getElementById('native-afx-title').textContent.includes('Stereo Lowpass')`),
   'example low-pass selected in the generated panel');
  await evaluate(`document.getElementById('native-afx-track').focus()`);
  await key('Home','Home',36);
  await untilDom(async()=>await evaluate(`document.getElementById('native-afx-track').value==='0'`),'example low-pass targets loop 1');
  const lowpassPanel=await evaluate(`(()=>{const m=document.getElementById('native-afx-module');
    const c=document.getElementById('native-afx-cutoff'),r=document.getElementById('native-afx-resonance');
    return {controls:m.querySelectorAll('#native-afx-controls input[type=range]').length,
      cutoff:{min:Number(c.min),max:Number(c.max),step:Number(c.step),value:Number(c.value)},
      resonance:{min:Number(r.min),max:Number(r.max),step:Number(r.step),value:Number(r.value)},
      gain:!!document.getElementById('native-afx-gain'),pan:!!document.getElementById('native-afx-pan')};})()`);
  assert.equal(lowpassPanel.controls,2,'one generated control per example low-pass descriptor');
  assert.deepEqual(lowpassPanel.cutoff,{min:20,max:20000,step:1,value:1200},'example cutoff descriptor');
  assert.deepEqual(lowpassPanel.resonance,{min:0.5,max:10,step:0.01,value:0.71},'example resonance descriptor');
  assert(!lowpassPanel.gain&&!lowpassPanel.pan,'the example low-pass panel has no gain/pan controls');
  const lowpassEdit=cli('afx','set','--id','aion.example.stereo-lowpass','--track','1',
   '--cutoff','2500','--resonance','1.2');
  assert(lowpassEdit.ok&&lowpassEdit.applied,JSON.stringify(lowpassEdit));
  await untilDom(async()=>await evaluate(`Number(document.getElementById('native-afx-cutoff').value)===2500&&
   Math.abs(Number(document.getElementById('native-afx-resonance').value)-1.2)<1e-9`),
   'generated example controls follow the CLI edit');
  const lowpassAfter=cli('status');
  const lowpassStored=lowpassAfter.afx.find(e=>e.id==='aion.example.stereo-lowpass');
  assert(Math.abs(lowpassStored.tracks[0].values.cutoff-2500)<1e-6&&
   Math.abs(lowpassStored.tracks[0].values.resonance-1.2)<1e-6,'example low-pass values committed');
  console.log('PASS actual Standalone WebView2/CLI AFX file import, generated per-track controls, escaping, reload, scheduled edit, muted output');
 } finally {
  try {fs.unlinkSync(file);} catch {}
  socket.close();
 }
})().catch(error=>{console.error(error);socket?.close();process.exitCode=1;});
