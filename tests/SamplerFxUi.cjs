// SPDX-License-Identifier: AGPL-3.0-only
// Focused presentation/command adapter coverage for the sampler regular FX
// chain. Exercises the production looper.js block with native-shaped snapshots
// and verifies shared catalog metadata, serialized exact-target edits,
// optimistic replies, pending intents, preset catalogs and generated markup.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
(async()=>{
 const root=path.resolve(__dirname,'..');
 const make=()=>({children:[],dataset:{},style:{},listeners:{},className:'',id:'',textContent:'',value:'',checked:false,disabled:false,title:'',type:'',
  append(...nodes){for(const node of nodes){this.children.push(node);node.parent=this;}},
  replaceChildren(...nodes){this.children=[];this.append(...nodes);},
  remove(){if(this.parent)this.parent.children.splice(this.parent.children.indexOf(this),1);},
  addEventListener(name,fn){this.listeners[name]=fn;},
  setAttribute(name,value){this[name]=value;},getAttribute(name){return this[name]??null;},
  querySelector(){return null;},closest(){return null;},scrollIntoView(){this.revealed=true;}});
 const mount=make(),fxContainer=make();
 const sharedDocument={createElement:()=>make(),getElementById:id=>id==='fx-controls-container'?fxContainer:null,activeElement:null};
 const sharedWindow={};
 const regular={window:sharedWindow,document:sharedDocument,console,Promise};
 vm.createContext(regular);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8'),regular);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/reverb.js'),'utf8'),regular);
 const shared=sharedWindow.AionTrackFx;
 assert(shared&&sharedWindow.AionReverbPresetNames?.length===17,'shared catalog and reverb preset list are exported once');
 const first=shared.index('QCO'), second=shared.index('QC');
 assert.deepEqual(Array.from(shared.ordered('OCQCOA',first)),['O','C','Q']);
 assert.equal(second.has('O'),false);
 first.delete('Q');
 assert.equal(second.get('Q').toggle,'eQ');
 assert.deepEqual(Array.from(shared.ordered('',second)),[]);
 const metadata=shared.index(shared.trackSupportedLetters);
 assert.deepEqual([...metadata.keys()].sort(),['B','C','D','F','G','K','O','Q','T','Z']);
 assert.equal(shared.defaultOrder(metadata),'QCTFODBKZG','sampler default order derives from shared regular loop default and supported metadata');
 assert.equal(shared.defaultOrder(),shared.defaultChainOrder,'default order helper falls back to the shared loop default');
 for(const meta of metadata.values()){
  const loop=sharedWindow.AionEffectCatalog.find(entry=>entry.letter===meta.letter)||
   (meta.letter==='O'?shared.overdrive:null);
  assert(loop,'shared metadata has a loop reference entry for '+meta.letter);
  assert.equal(meta.letter,loop.letter);
  assert.equal(meta.color,loop.color);
  assert.equal(meta.toggle,loop.toggle);
  assert.equal(meta.panelKey,meta.letter==='O'?'drive':loop.key);
  assert.equal(meta.schema,meta.letter==='T'?'distortion':meta.letter==='O'?'overdrive':meta.letter==='F'?'fuzz':meta.key);
  assert.equal(meta.driveIndex,meta.letter==='T'?0:meta.letter==='O'?1:meta.letter==='F'?2:undefined);
 }
 assert.equal(shared.schema(metadata.get('B')).presets,sharedWindow.AionReverbPresetNames,'shared reverb schema uses the exported preset list');
 assert.deepEqual(Array.from(shared.schema(metadata.get('B')).names),['volume','mix','duration','decay','damp','predelay']);
 const catalogOverdrive=shared.index('QCO').get('O');
 assert.equal(catalogOverdrive.backend,'native:overdrive');
 assert.deepEqual(JSON.parse(JSON.stringify(shared.index('O',[]).get('O'))),JSON.parse(JSON.stringify(catalogOverdrive)),
  'fallback Overdrive metadata derives from the single catalog entry');
 const droneFull=shared.fullPresetEntries([
  {name:'Drone Wide',group:'Basic',available:true},
  {name:'Needs Arp',available:false,reason:'Arp unavailable'},
  {name:'',available:true}],{unavailableSuffix:' unavailable',
  availableTitle:'Full FX preset (order, values, enabled state)',unavailableTitle:'Unavailable'});
 assert.deepEqual(JSON.parse(JSON.stringify(droneFull.map(entry=>[entry.value,entry.group,entry.label,entry.disabled,entry.title]))),[
  ['Drone Wide','Basic','[FULL] Drone Wide',false,'Full FX preset (order, values, enabled state)'],
  ['Needs Arp','','[FULL] Needs Arp unavailable',true,'Arp unavailable']],'drone full-preset options keep verified labels and guards');
 const samplerSharedFull=shared.fullPresetEntries([{name:'Init / Clean',available:true},{name:'Needs Arp',available:false}]);
 assert.deepEqual(JSON.parse(JSON.stringify(samplerSharedFull.map(entry=>[entry.label,entry.disabled,entry.title]))),[
  ['[FULL] Init / Clean',false,'Load Complete Sampler FX Preset'],
  ['[FULL] Needs Arp — unavailable',true,'Unavailable in this native build']],'sampler full-preset options keep verified labels and fallbacks');
 const eqValues=Array(24).fill(0), delayValues=[.375,4,3000,.4,0,.8,0];
 const makeChain=()=>({order:'QCDB',
  reverse:false,
  equalizer:{enabled:true,preset:1,values:[...eqValues]},
  compressor:{enabled:false,preset:0,values:[-16,4,10,.01,.15,2,1]},
  delay:{enabled:true,preset:0,values:[...delayValues],repeatMode:'feedback',repeatCount:1},
  drives:[{enabled:false,preset:0,values:[40,.5,4000,.8,1]},{enabled:true,preset:0,values:[8,0,6000,.9,1]},{enabled:false,preset:0,values:[45,0,3000,.5,1]}],
  reverb:{enabled:true,preset:5,engine:'convolution',room:'hall',values:[1,.15,1.2,1.8,20000,0]},
  dusk:{enabled:false,preset:0,values:[1500,.2,.5,0,0,.4,0,.8]},
  zigZ:{enabled:false,preset:0,values:[4,.7,0]},
  griz:{enabled:false,preset:0,values:[4,1,.8,.5,10,0,1,0,1]}});
 let revision=7, chain=makeChain();
 const requests=[],errors=[],panels=[];
 const gates=[];
 const deferNext=()=>{let release;const promise=new Promise(resolve=>{release=resolve;});gates.push(promise);return ()=>release();};
 const flush=async(n=12)=>{for(let i=0;i<n;++i)await Promise.resolve();};
 let rejectNext=null;
 sharedWindow.AionEffectUiSchemas={
  eq:{names:Array.from({length:24},(_,i)=>'eq'+i),presets:['Drums']},
  compressor:{names:['threshold','ratio','knee','attack','release','gain','mix'],presets:['default']},
  delay:{names:['time','repetitions','damp','mix','panSpeed','panDepth','sync'],presets:['default']},
  distortion:{names:['amount','shape','tone','volume','mix'],indices:[0,1,2,3,4],presets:['default']},
  overdrive:{names:['drive','tone','volume','mix'],indices:[0,2,3,4],presets:['Clean Boost']},
  fuzz:{names:['gain','bias','tone','volume','mix'],indices:[0,2,3,4],presets:['Big Muff']},
  dusk:{names:['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'],presets:['default']},
  zigZ:{names:['rate','depth','phase'],presets:['default']},
  griz:{names:['rate','wave','depth','bias','drive','vcfMode','makeup','slewLimit','mix'],presets:['default']}};
 const context={window:sharedWindow,
  document:sharedDocument,
  console,Promise,Map,Set,Number,Date,JSON,Math,alive:true,notify:message=>errors.push(String(message)),
  enabled:()=>true,error:'',equalizer:{lastLabel:'',selected:'',registerScope(key,label){this.lastLabel=label;},selectScope(key){this.selected=key;return true;}},
  snapshot:{generation:3,audioReady:true,
   fullPresets:[{name:'Init / Clean',available:true},{name:'Needs Arp',available:false,reason:'Arp unavailable'}],
   samplerFullPresets:[{name:'Init / Clean',available:true},{name:'Needs Arp',available:false,reason:'Arp unavailable'}],
   chainPresets:[{kind:'factory',name:'Master Glue',order:'QCG'},{kind:'factory',name:'Full With Arp',order:'AKQ'},{kind:'user',id:4,name:'Saved Sampler',order:'QDB'}],
   samplerCount:10,
   samplers:Array.from({length:10},(_,id)=>({id,name:`Sampler ${id+1}`,signalChain:'QCDB',chainRevision:revision,chain:structuredClone(chain)}))},
  rpc:async request=>{
   requests.push(structuredClone(request));
   if(gates.length)await gates.shift();
   if(rejectNext&&rejectNext.action===request.action){const reply=rejectNext;rejectNext=null;return reply.reply;}
   if(request.operation!=='sampler')return {ok:true,schema:1,controls:[],presets:[]};
   if(request.action==='chainGet')return {ok:true,chain:structuredClone(chain),chainRevision:revision};
   if(request.action==='chainSet'||request.action==='fullPreset'||request.action==='chainPreset'||request.action==='chainPresetById'){
    if(request.expectedRevision!==undefined&&request.expectedRevision!==revision)return {ok:false,error:'changed'};
    if(request.action==='chainSet'){
     if(request.effect==='reverse'){
      if(request.reset)chain.reverse=false;
      if(request.enabled!==undefined)chain.reverse=!!request.enabled;
     }else if(request.effect==='drive'&&Number.isInteger(request.index)){
      const target=chain.drives[request.index];
      if(request.values)target.values=request.values;
      if(request.enabled!==undefined)target.enabled=request.enabled;
      if(request.reset)target.enabled=false;
     }else if(request.effect){
      const target=chain[request.effect];
      if(!target)return {ok:false,error:'unknown effect'};
      if(request.values)target.values=request.values;
      if(request.enabled!==undefined)target.enabled=request.enabled;
      if(request.preset!==undefined)target.preset=request.preset;
      if(request.width){target.values[3+3*(request.width.band-1)+2]=2.5;target.preset=0;}
      if(request.repeatMode!==undefined)target.repeatMode=request.repeatMode;
      if(request.repeatCount!==undefined)target.repeatCount=request.repeatCount;
      if(request.reset){target.enabled=false;target.preset=0;}
     }
     if(request.order!==undefined)chain.order=request.order;
    }
    return {ok:true,chain:structuredClone(chain),chainRevision:++revision};
   }
   return {ok:false,error:'unsupported'};
  }};
 const syncSnapshot=()=>{
  for(const sampler of context.snapshot.samplers){
   sampler.signalChain=String(chain.order??'');
   sampler.chain=structuredClone(chain);
   sampler.chainRevision=revision;
  }
 };
 context.window.AionCreateEffectPanel=({key,target})=>{
  const module=make();module.header=make();module.append(module.header);
  const panel={module,target,key,update(){this.updates=(this.updates||0)+1;},destroy(){this.destroyed=true;}};
  panels.push(panel);return panel;};
 context.window.AionFxNavigation={addReturn(module,source,label){module.header.returnSource=source;module.header.returnLabel=label;},
  reveal(element){if(element)element.revealed=true;}};
 vm.createContext(context);
 const text=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const begin=text.indexOf('            // Native sampler regular FX chain');
 const end=text.indexOf('            const bindPad = id => {',begin);
 assert(begin>=0&&end>begin,'sampler FX adapter block exists');
 const names='samplerFxRequest,samplerFxTarget,samplerEffectRequest,samplerFxByLetter,samplerChainView,cacheSamplerFxReply,samplerChainPresetCatalog,syncSamplerChainPresetSelect,syncSamplerFullPresetSelect,renderSamplerFx,renderSamplerFxLinks';
 vm.runInContext(text.slice(begin,end)+`\nthis.fx={${names}};`,context);
 const fx=context.fx;
 assert.deepEqual([...fx.samplerFxByLetter.keys()].sort(),['B','C','D','F','G','K','O','Q','T','Z']);
 const meta=fx.samplerFxByLetter.get('O');
 assert.equal(meta.panelKey,'drive');
 assert.equal(meta.schema,'overdrive');
 assert.equal(meta.driveIndex,1);
 const target=fx.samplerFxTarget(0,meta,mount);
 assert.equal(target.kind,'sampler');assert.equal(target.variant.name,'overdrive');assert.equal(target.variant.code,'O');
 assert.deepEqual(JSON.parse(JSON.stringify(target.state(context.snapshot).values)),{drive:8,tone:6000,volume:.9,mix:1});
 assert.equal(target.repeatOwner(context.snapshot).track,0);
 const overdrive=await target.dispatch('set',{values:{tone:4000}});
 assert.equal(overdrive.ok,true);
 const overdriveRequest=requests.at(-1);
 assert.equal(overdriveRequest.operation,'sampler');assert.equal(overdriveRequest.action,'chainSet');
 assert.equal(overdriveRequest.effect,'drive');assert.equal(overdriveRequest.index,1);
 assert.deepEqual(Array.from(overdriveRequest.values),[8,0,4000,.9,1]);
 // Accepted reply renders immediately while the polled snapshot is still base.
 assert.equal(target.state(context.snapshot).values.tone,4000,'accepted reply state is visible before snapshot refresh');
 assert(JSON.parse(target.repeatOwner(context.snapshot).epoch).drives[1].values[2]===4000,'repeat owner follows the optimistic chain');
 syncSnapshot();
 const reverbTarget=fx.samplerFxTarget(0,fx.samplerFxByLetter.get('B'),mount);
 assert.equal(reverbTarget.capabilities.machineEngine,false);
 const reverbState=reverbTarget.state(context.snapshot);
 assert.equal(reverbState.preset,'hall');
 assert.equal(reverbState.room,'hall','sampler reverb state shares the normal state contract');
 const reverbReply=await reverbTarget.dispatch('preset',{preset:'small',engine:'convolution'});
 assert.equal(reverbReply.ok,true);
 assert.equal(requests.at(-1).preset,'small');
 syncSnapshot();
 const eqTarget=fx.samplerFxTarget(0,fx.samplerFxByLetter.get('Q'),mount);
 const widthReply=await eqTarget.dispatch('width',{band:1,edge:1800});
 assert.equal(widthReply.ok,true);
 assert.deepEqual(requests.at(-1).width,{band:1,edge:1800});
 assert.equal(typeof eqTarget.curve,'function');
 await eqTarget.curve();
 assert.equal(requests.at(-1).operation,'equalizer');
 assert.equal(requests.at(-1).action,'curve');
 assert.equal(requests.at(-1).samplerId,0);
 const compTarget=fx.samplerFxTarget(0,fx.samplerFxByLetter.get('C'),mount);
 assert.equal(typeof compTarget.curve,'function');
 await compTarget.curve();
 assert.equal(requests.at(-1).operation,'compressor');
 assert.equal(requests.at(-1).action,'curve');
 assert.equal(requests.at(-1).samplerId,0);
 const delayTarget=fx.samplerFxTarget(0,fx.samplerFxByLetter.get('D'),mount);
 assert.equal(delayTarget.curve,undefined);
 const repeatReply=await delayTarget.dispatch('repeats',{repeatMode:'exact',repeatCount:3});
 assert.equal(repeatReply.ok,true);
 const delayState=delayTarget.state(context.snapshot);
 assert.equal(delayState.repeatMode,'exact');assert.equal(delayState.repeatCount,3);
 assert.equal(delayState.values.time,.375);
 assert.equal(JSON.parse(delayTarget.repeatOwner(context.snapshot).epoch).delay.repeatMode,'exact','repeat owner follows the accepted repeat reply before the snapshot refreshes');
 syncSnapshot();
 // Rejected edits keep the cached accepted state coherent and report errors.
 revision+=1;
 const stale=await eqTarget.dispatch('set',{values:{lsGain:3}});
 assert.equal(stale.ok,false);assert(errors.length>0);
 assert.equal(context.snapshot.samplers[0].chainRevision,revision-1);
 syncSnapshot();
 const presetCatalog=fx.samplerChainPresetCatalog();
 assert.equal(presetCatalog.find(entry=>entry.value==='factory:Master Glue').disabled,false);
 assert.equal(presetCatalog.find(entry=>entry.value==='factory:Full With Arp').disabled,true);
 assert.equal(presetCatalog.find(entry=>entry.value==='user:4').disabled,false);
 // User presets with unsupported known letters are honestly unavailable too.
 context.snapshot.mixer={chainPresets:[{id:8,name:'Unsupported User',order:'QAQ'},{id:9,name:'With Arp',order:'QA'}]};
 const unsupportedCatalog=fx.samplerChainPresetCatalog();
 assert.equal(unsupportedCatalog.find(entry=>entry.value==='user:8').disabled,true,'repeated user order stays disabled');
 assert.equal(unsupportedCatalog.find(entry=>entry.value==='user:9').disabled,true,'unsupported known user letter is disabled');
 assert(unsupportedCatalog.find(entry=>entry.value==='user:9').title.includes('A'));
 delete context.snapshot.mixer;
 const chainPresetReply=await fx.samplerFxRequest(0,()=>({action:'chainPreset',preset:'Master Glue'}));
 assert.equal(chainPresetReply.ok,true);assert.equal(requests.at(-1).action,'chainPreset');
 syncSnapshot();
 // Full-preset selector marks unavailable entries without dispatching them.
 const fullSelect=make();fx.syncSamplerFullPresetSelect(fullSelect);
 assert.equal(fullSelect.children.length,3);assert.equal(fullSelect.children[1].disabled,false);assert.equal(fullSelect.children[2].disabled,true);
 // A snapshot without the sampler catalog must fail closed instead of borrowing
 // the loop-only full preset availability.
 const samplerFullCatalog=context.snapshot.samplerFullPresets;
 delete context.snapshot.samplerFullPresets;
 const legacyFull=make();fx.syncSamplerFullPresetSelect(legacyFull);
 assert.equal(legacyFull.children.length,3);
 assert.equal(legacyFull.children.slice(1).every(option=>option.disabled),true);
 assert.equal(legacyFull.children[1].title,'Sampler full preset catalog unavailable');
 context.snapshot.samplerFullPresets=samplerFullCatalog;
 // Named sampler scope renders shared regular panels in chain order and provides back navigation.
 const scope=fx.renderSamplerFx(0);
 assert.equal(context.equalizer.selected,'');
 assert.deepEqual(panels.map(panel=>panel.key),['eq','compressor','delay','reverb']);
 assert.equal(panels[3].module.header.returnLabel,'Return to Sampler 1');
 assert.equal(panels.every(panel=>panel.updates>0),true);
 const linkContainer=make();
 const linkRoot={querySelector:selector=>selector.includes('data-sampler-fx-links')?linkContainer:null,scrollIntoView(){this.revealed=true;}};
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.deepEqual(linkContainer.children.map(holder=>holder.children[0].dataset.samplerFx),['reverse','Q','C','D','B']);
 assert.equal(linkContainer.children[0].children[0].checked,false);
 assert.equal(linkContainer.children[1].children[0].checked,true);
 assert.equal(linkContainer.children[2].children[0].checked,false);
 linkContainer.children[1].children[1].listeners.click({stopPropagation(){}});
 assert.equal(context.equalizer.selected,'sampler-0');
 assert.equal(panels[0].module.revealed,true);
 // In-flight Reverse intent survives a stale repaint before the reply and
 // renders the accepted reply immediately while the snapshot is still base.
 const reverse=linkContainer.children[0].children[0];
 let gate=deferNext();
 reverse.checked=true;
 const reversePending=reverse.listeners.change();
 await flush();
 assert.equal(requests.at(-1).action,'chainGet');
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,true,'pending Reverse intent survives a poll before acceptance');
 gate();
 await reversePending;
 assert.equal(requests.at(-1).action,'chainSet');
 assert.equal(requests.at(-1).effect,'reverse');
 assert.equal(requests.at(-1).enabled,true);
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,true,'accepted Reverse reply renders while snapshot still holds base');
 assert.equal(linkContainer.children.length,5,'Reverse bypass/repaint keeps chain links');
 // A stale poll carrying the base revision cannot revert the accepted reply.
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,true);
 syncSnapshot();
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,true);
 // Rapid Reverse clicks are serialized and retain the newest visual intent
 // while an earlier reply is still pending.
 chain.reverse=false;syncSnapshot();fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,false);
 const rapidBase=revision;
 const beforeRapid=requests.length;
 gate=deferNext();
 reverse.checked=true;
 const firstRapid=reverse.listeners.change();
 await flush();
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,true);
 reverse.checked=false;
 const secondRapid=reverse.listeners.change();
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,false,'newest pending Reverse intent stays visible');
 gate();
 const rapidReplies=await Promise.all([firstRapid,secondRapid]);
 assert.deepEqual(rapidReplies.map(reply=>reply.ok),[true,true]);
 assert.equal(chain.reverse,false);
 const rapidRequests=requests.slice(beforeRapid);
 assert.deepEqual(rapidRequests.map(request=>[request.action,request.effect??'',request.enabled??null,request.expectedRevision??null]),[
  ['chainGet','',null,null],
  ['chainSet','reverse',true,rapidBase],
  ['chainGet','',null,null],
  ['chainSet','reverse',false,rapidBase+1]
 ]);
 syncSnapshot();
 // A rejected Reverse edit rolls back the pending visual intent and reports.
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 gate=deferNext();
 reverse.checked=true;
 const rejectedPending=reverse.listeners.change();
 await flush();
 rejectNext={action:'chainSet',reply:{ok:false,error:'Rejected Reverse edit'}};
 gate();
 const rejectedReply=await rejectedPending;
 assert.equal(rejectedReply.ok,false);
 assert(errors.at(-1).includes('Rejected Reverse edit'));
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,false,'rejected Reverse restores authoritative state');
 assert.equal(chain.reverse,false);
 // Follow-up toggle after rejection recovers normally.
 reverse.checked=true;
 const recovered=reverse.listeners.change();
 assert.equal((await recovered).ok,true);
 assert.equal(chain.reverse,true);
 syncSnapshot();
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.equal(reverse.checked,true);
 // Regular effect bypass keeps its link and panel while in flight, then uses
 // the accepted reply before the polled snapshot catches up.
 const eqLink=linkContainer.children[1].children[0];
 const eqHolder=linkContainer.children[1];
 const staleSnapshotChain=structuredClone(context.snapshot.samplers[0].chain);
 gate=deferNext();
 eqLink.checked=false;
 const eqPending=eqLink.listeners.change();
 await flush();
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 fx.renderSamplerFx(0);
 assert.equal(eqLink.checked,false,'pending EQ bypass intent survives a stale poll');
 assert.equal(eqHolder.children[1].dataset.placed,'true','bypass keeps the chain link');
 assert.equal(eqHolder.dataset.effectKey,'eq');
 assert.equal(panels[0].target.state(context.snapshot).enabled,false,'panel state shares the pending intent');
 assert.equal(JSON.parse(panels[0].target.repeatOwner(context.snapshot).epoch).equalizer.enabled,false,'repeat owner shares the pending bypass intent');
 assert.deepEqual(staleSnapshotChain,structuredClone(context.snapshot.samplers[0].chain),'snapshot chain was not mutated by intents');
 gate();
 assert.equal((await eqPending).ok,true);
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 fx.renderSamplerFx(0);
 assert.equal(eqLink.checked,false,'accepted bypass reply renders immediately');
 assert.equal(panels[0].target.state(context.snapshot).enabled,false,'panel uses accepted optimistic reply');
 assert.equal(JSON.parse(panels[0].target.repeatOwner(context.snapshot).epoch).equalizer.enabled,false,'repeat owner uses the accepted optimistic reply');
 assert.equal(eqHolder.children[1].dataset.placed,'true','bypass accepted state preserves links');
 assert.equal(requests.at(-1).action,'chainSet');assert.equal(requests.at(-1).effect,'equalizer');
 syncSnapshot();
 // Rejected parameter edit does not replace the last accepted panel state.
 const acceptedState=structuredClone(panels[0].target.state(context.snapshot));
 rejectNext={action:'chainSet',reply:{ok:false,error:'Rejected EQ parameter'}};
 const rejectedParam=await panels[0].target.dispatch('set',{values:{eq0:4}});
 assert.equal(rejectedParam.ok,false);
 assert(errors.at(-1).includes('Rejected EQ parameter'));
 assert.deepEqual(JSON.parse(JSON.stringify(panels[0].target.state(context.snapshot))),JSON.parse(JSON.stringify(acceptedState)));
 syncSnapshot();
 // Renaming the sampler updates the existing named panels' return navigation.
 context.snapshot.samplers[0].name='DJ Lead';
 fx.renderSamplerFx(0);
 assert.equal(panels[3].module.header.returnLabel,'Return to DJ Lead');
 // Unsupported positions remain visible, unavailable and non-interactive.
 chain.order='QAVC';syncSnapshot();
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.deepEqual(linkContainer.children.map(holder=>holder.children[0].dataset.samplerFx),['reverse','Q','A','V','C']);
 assert.equal(linkContainer.children[2].dataset.unavailable,'true');
 assert.equal(linkContainer.children[2].children[0].disabled,true);
 assert.equal(linkContainer.children[3].dataset.unavailable,'true');
 assert.equal(linkContainer.children[2].children[1].disabled,true);
 // Legacy-missing sampler chain data derives the neutral default chain from
 // shared regular metadata and shows every matching link immediately.
 const derivedDefault=shared.defaultOrder(metadata);
 const legacyChain=makeChain();
 delete legacyChain.order;
 for(const key of ['equalizer','compressor','delay','reverb','dusk','zigZ','griz'])legacyChain[key].enabled=false;
 for(const drive of legacyChain.drives)drive.enabled=false;
 legacyChain.reverse=false;
 context.snapshot.samplers[9]={id:9,name:'Legacy Sampler',chainRevision:0,chain:structuredClone(legacyChain)};
 const legacyLinks=make();
 fx.renderSamplerFxLinks(9,{querySelector:s=>s.includes('data-sampler-fx-links')?legacyLinks:null,scrollIntoView(){}},context.snapshot.samplers[9]);
 assert.deepEqual(legacyLinks.children.map(h=>h.children[0].dataset.samplerFx),['reverse',...derivedDefault]);
 assert(legacyLinks.children.slice(1).every(h=>!h.dataset.unavailable&&h.children[1].dataset.placed==='true'&&!h.children[0].disabled&&!h.children[0].checked),'legacy-missing sampler shows every neutral matching link');
 // Explicitly empty chain data stays empty instead of gaining the default.
 context.snapshot.samplers[8]={id:8,name:'Empty Sampler',signalChain:'',chainRevision:0,chain:{...structuredClone(legacyChain),order:''}};
 const emptyLinks=make();
 fx.renderSamplerFxLinks(8,{querySelector:s=>s.includes('data-sampler-fx-links')?emptyLinks:null,scrollIntoView(){}},context.snapshot.samplers[8]);
 assert.deepEqual(emptyLinks.children.map(h=>h.children[0].dataset.samplerFx),['reverse']);
 console.log('PASS: sampler FX shared metadata, optimistic replies/intents, bypass link preservation, rejected rollback, serialized revisions, honest preset catalogs, named scope and markup');
 const markupSource=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8');
 const markupCtx={window:{}};vm.createContext(markupCtx);
 vm.runInContext(markupSource,markupCtx);
 const markup=markupCtx.window.AionSamplerMarkup([{id:0,name:'Lead',volume:.8,pan:5,speed:1,looping:true,hasClip:true,clipFrames:8,clipSampleRate:8000,signalChain:'QCDB',chain:{reverse:true}}]);
 for(const token of ['data-sampler-fx-toolbar="0"','data-sampler-fx-open="0"','data-sampler-full-preset="0"','data-sampler-chain-preset="0"','data-sampler-chain="0"','data-sampler-mixin-link="0"','data-sampler-fx-links="0"','data-sampler-reverse="0"'])assert(markup.includes(token),'sampler markup retains '+token);
 assert.equal(markup.includes('data-sampler-chain="0" maxlength="256" value="QCDB"'),true);
 const sharedMarkupCtx={window:{AionTrackFx:shared}};vm.createContext(sharedMarkupCtx);
 vm.runInContext(markupSource,sharedMarkupCtx);
 const derivedMarkup=sharedMarkupCtx.window.AionSamplerMarkup([{id:0,name:'Legacy',volume:.8,pan:5,speed:1,looping:true,hasClip:false,clipFrames:0,clipSampleRate:0}]);
 assert(derivedMarkup.includes('data-sampler-chain="0" maxlength="256" value="QCTFODBKZG"'),'legacy-missing sampler markup derives the default chain from shared metadata');
 const explicitEmptyMarkup=sharedMarkupCtx.window.AionSamplerMarkup([{id:1,name:'Empty',volume:.8,pan:5,speed:1,looping:true,hasClip:false,clipFrames:0,clipSampleRate:0,signalChain:''}]);
 assert(explicitEmptyMarkup.includes('data-sampler-chain="1" maxlength="256" value=""'),'explicit empty sampler markup stays empty');
 console.log('PASS: sampler card markup keeps reference controls and adds shared FX toolbar hooks');
  // Focused bootstrap-order regression: production calls createSamplerUi()
  // before the shared equalizer const is initialized. Evaluate the complete
  // production function in that real TDZ order so sliced VM fixtures cannot
  // hide an eager equalizer dependency or break its deferred resolution.
  {
   const samplerDecl=/const samplerUi\s*=\s*createSamplerUi\(\).*;/.exec(text);
   const equalizerDecl=/const equalizer\s*=\s*window\.AionEqualizerUI\(/.exec(text);
   assert(samplerDecl&&equalizerDecl&&samplerDecl.index<equalizerDecl.index,
    'production boot order still constructs samplerUi before equalizer');
   const samplerStart=text.indexOf('        function createSamplerUi() {');
   const samplerEnd=text.indexOf('        // Native tracker transport.',samplerStart);
   assert(samplerStart>=0&&samplerEnd>samplerStart,'production createSamplerUi source exists');
   const samplerSource=text.slice(samplerStart,samplerEnd).trimEnd();
   assert(samplerSource.endsWith('}'),'complete createSamplerUi function extracted');
   const startupEl=()=>{const el=make();el.style.setProperty=()=>{};el.classList={toggle(){}};el.querySelectorAll=()=>[];return el;};
   const container=startupEl(),fxContainer=startupEl();
   const controls=new Map();
   const padRoot=startupEl();
   const padNames=['action','load','name','mute','solo','loop','reverse','normalize'];
   padRoot.querySelector=selector=>{
    for(const name of padNames)if(selector===`[data-sampler-${name}="0"]`){
     if(!controls.has(name))controls.set(name,startupEl());
     return controls.get(name);
    }
    return null;
   };
   const startupDocument={
    createElement:()=>startupEl(),
    getElementById:id=>id==='samplers-content'?container:id==='sampler-track-0'?padRoot:id==='fx-controls-container'?fxContainer:null,
    activeElement:null
   };
   const startupWindow={};
   const startup={window:startupWindow,document:startupDocument,console,Promise,Map,Set,Number,Date,JSON,Math};
   vm.createContext(startup);
   vm.runInContext(fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8'),startup);
   vm.runInContext(fs.readFileSync(path.join(root,'resources/native/reverb.js'),'utf8'),startup);
   startup.snapshot={generation:1,audioReady:true,
    samplers:[{id:0,name:'Startup Sampler',signalChain:'',chain:{}}]};
   startup.enabled=()=>true;
   startup.notify=()=>{};
   startup.rpc=async()=>({ok:true});
   startup.alive=true;
   startup.error='';
   startupWindow.AionSamplerMarkup=()=>'';
   startupWindow.AionSamplerMeta=()=>({state:'stopped',color:'#0ff',label:'STOPPED',action:'PLAY',canPlay:true,active:false,duration:0});
   const probe='(() => {\n'+
    ' const samplerUi = createSamplerUi();\n'+
    ' const equalizer = { registeredKey:null, lastLabel:null, registerScope(key,label){this.registeredKey=key;this.lastLabel=label;}, unregisterScope(){} };\n'+
    ' globalThis.startupProbe = { samplerUi, equalizer };\n'+
    samplerSource+'\n'+
    '})();';
   vm.runInContext(probe,startup);
   const startupProbe=startup.startupProbe;
   assert.equal(typeof startupProbe.samplerUi.refresh,'function','sampler UI constructs before equalizer is initialized');
   startupProbe.samplerUi.refresh();
   assert.equal(startupProbe.equalizer.registeredKey,'sampler-0','sampler scope registers with the initialized equalizer');
   assert.equal(startupProbe.equalizer.lastLabel,'Startup Sampler');
   console.log('PASS: sampler FX bootstrap constructs before equalizer declaration and resolves lazy scope ownership after initialization');
  }
})().then(()=>process.exit(0)).catch(error=>{console.error(error);process.exit(1);});
