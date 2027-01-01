const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
module.exports=(async()=>{
 const root=path.resolve(__dirname,'..');
 const make=()=>({children:[],dataset:{},style:{},listeners:{},classList:{contains:()=>true},
  append(...nodes){for(const node of nodes){node.parent?.children.splice(node.parent.children.indexOf(node),1);this.children.push(node);node.parent=this;}},
  remove(){if(this.parent)this.parent.children.splice(this.parent.children.indexOf(this),1);},
  replaceChildren(){for(const node of this.children)node.parent=null;this.children=[];},
  setAttribute(name,value){this[name]=value;},addEventListener(name,fn){this.listeners[name]=fn;},
  closest(){return null;},scrollIntoView(){this.revealed=true;},
  querySelector(selector){return selector==='.module-header'?this.header:null;},
  querySelectorAll(){return this.children.flatMap(holder=>holder.children.filter(child=>child.dataset.droneFx));}});
 const mount=make(),sourceRow=make(),linkRow=make(),cards=[{id:0,root:sourceRow}];sourceRow.querySelector=()=>linkRow;
 let native={order:'CQ',equalizer:{enabled:false,preset:0,values:Array(24).fill(0)},compressor:{enabled:true,preset:0,values:[-16,4,10,.01,.15,2,1]},
  delay:{enabled:true,preset:0,values:[.375,4,3000,.4,0,.8,0],repeatMode:'feedback',repeatCount:1},
  drives:[{enabled:false,preset:0,values:[40,.5,4000,.8,1]},{enabled:true,preset:0,values:[8,0,6000,.9,1]},{enabled:false,preset:0,values:[45,0,3000,.5,1]}]};
 let revision=1;
 const requests=[],panels=[],errors=[];
 const context={window:{},document:{createElement:()=>make(),getElementById:()=>mount,querySelector:()=>null,activeElement:null},
  console,Promise,Map,Set,Number,alive:true,snapshot:{generation:1,audioReady:true,drones:[
   {id:0,name:'Night',signalChain:'CQ',chain:structuredClone(native)},
   {id:1,name:'Day',signalChain:'DO',chain:structuredClone(native)}]},
  entries:cards,current:id=>context.snapshot.drones[id],notify:message=>errors.push(message),
  equalizer:{registerScope(key,label){this.lastLabel=label;},selectScope(key){this.selected=key;return true;}},
  rpc:async request=>{
   requests.push(structuredClone(request));
   if(request.action==='chainGet')return {ok:true,chain:structuredClone(native),chainRevision:revision};
   if(request.action==='chainSet'){
    if(request.expectedRevision!==revision)return {ok:false,error:'changed'};
    if(request.order!==undefined)native.order=request.order;
    const target=request.effect==='drive'&&Number.isInteger(request.index)?native.drives[request.index]:native[request.effect];
    if(!target)return {ok:false,error:'unknown effect'};
    if(request.values)target.values=request.values;
    if(request.enabled!==undefined)target.enabled=request.enabled;
    if(request.repeatMode!==undefined)target.repeatMode=request.repeatMode;
    if(request.repeatCount!==undefined)target.repeatCount=request.repeatCount;
    return {ok:true,chain:structuredClone(native),chainRevision:++revision};
   }
   return {ok:false};
  }};
 vm.createContext(context);
 for(const name of ['equalizer','compressor','delay','reverb'])vm.runInContext(fs.readFileSync(path.join(root,`resources/native/${name}.js`),'utf8'),context);
 context.window.AionEffectUiSchemas.overdrive={names:['drive','tone','volume','mix'],indices:[0,2,3,4],presets:['Clean Boost','American Sparkle'],defaults:[8,6000,.9,1]};
 context.window.AionCreateEffectPanel=({key,target})=>{
  const module=make();module.header=make();module.append(module.header);
  const panel={module,target,key,update(){},destroy(){this.destroyed=true;}};panels.push(panel);return panel;
 };
 const text=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const begin=text.indexOf('            // Drone targets provision');const end=text.indexOf('            const slider =',begin);
 assert(begin>=0&&end>begin);
 vm.runInContext(text.slice(begin,end)+'\nthis.fx={renderDroneFx,renderDroneLinks,openDroneFx,droneFxRequest,droneFxByLetter,droneFxTarget};',context);
 const overdriveTarget=context.fx.droneFxTarget(1,context.fx.droneFxByLetter.get('O'),mount);
 assert.deepEqual(JSON.parse(JSON.stringify(overdriveTarget.state().values)),{drive:8,tone:6000,volume:.9,mix:1},'overdrive maps the skipped stored slot to its regular controls');
 assert.deepEqual(JSON.parse(JSON.stringify(overdriveTarget.repeatOwner(context.snapshot))),{track:1,epoch:JSON.stringify(context.snapshot.drones[1].chain)},'drone delay repeat ownership carries the drone identity and stable chain epoch');
 const d=context.snapshot.drones[0];
 context.fx.renderDroneFx(d);context.fx.renderDroneLinks(d,sourceRow);
 assert.deepEqual(linkRow.children.map(holder=>holder.children[1].textContent),['Comp','eQ']);
 assert.deepEqual(panels.map(panel=>panel.key),['compressor','eq']);
 assert.equal(context.equalizer.lastLabel,'Night');
 linkRow.children[1].children[1].listeners.click();
 assert.equal(context.equalizer.selected,'drone-0');assert(panels[1].module.revealed);
 const back=panels[1].module.header.children.find(node=>node.dataset.fxReturn);
 assert(back,'regular panel has its source-return button');back.listeners.click({stopPropagation(){}});assert(sourceRow.revealed);
 const compressor=panels[0].target;
 await Promise.all([compressor.dispatch('set',{values:{threshold:-30}}),compressor.dispatch('set',{values:{ratio:8}})]);
 assert.equal(native.compressor.values[0],-30);assert.equal(native.compressor.values[1],8,'serial edits preserve earlier accepted fields despite a stale poll');
 assert(requests.filter(r=>r.action==='chainSet').every(r=>r.id===0&&Number.isSafeInteger(r.expectedRevision)&&r.order==='CQ'));
 revision+=1;await compressor.dispatch('set',{values:{gain:12}});assert.equal(native.compressor.values[5],2,'a newer external owner rejects a stale edit');assert(errors.length);
 d.signalChain='Q';context.fx.renderDroneFx(d);context.fx.renderDroneLinks(d,sourceRow);
 assert.deepEqual(linkRow.children.map(holder=>holder.children[1].dataset.droneFxLink),['Q'],'omitted compressor is hidden despite enabled=true');
 assert(panels[0].destroyed,'removed effect panel is destroyed');
 d.signalChain='';context.fx.renderDroneFx(d);context.fx.renderDroneLinks(d,sourceRow);
 assert.equal(linkRow.children.length,0,'empty chain has no fallback effects');
 assert.equal(mount.children[0].children.filter(child=>child.header).length,0,'removed effect panels are removed from the drone scope');
 assert(panels[1].destroyed,'remaining effect panel is destroyed');
 context.snapshot.drones[1].chain=structuredClone(native);
 const overdriveReply=await context.fx.droneFxRequest(1,context.fx.droneFxByLetter.get('O'),'set',{values:{tone:4000}});
 assert.equal(overdriveReply.ok,true,'overdrive edits reach its own drone chain');
 const overdriveRequest=requests.at(-1);
 assert.equal(overdriveRequest.action,'chainSet');assert.equal(overdriveRequest.effect,'drive');assert.equal(overdriveRequest.index,1);
 assert.deepEqual(Array.from(overdriveRequest.values),[8,0,4000,.9,1],'overdrive tone writes stored index 2 without shifting other controls');
 context.snapshot.drones[1].chain=structuredClone(native);
 const delayReply=await context.fx.droneFxRequest(1,context.fx.droneFxByLetter.get('D'),'repeats',{action:'repeats',repeatMode:'exact',repeatCount:3});
 assert.equal(delayReply.ok,true,'drone delay repeats reach its own chain');
 const delayRequest=requests.at(-1);
 assert.equal(delayRequest.action,'chainSet');assert.equal(delayRequest.effect,'delay');
 assert.equal(delayRequest.repeatMode,'exact');assert.equal(delayRequest.repeatCount,3);
 // B Reverb uses the shared convolution panel contract on an isolated drone.
 const reverbMeta=context.fx.droneFxByLetter.get('B');
 assert(reverbMeta&&reverbMeta.toggle==='revB'&&reverbMeta.color==='lightblue','drone catalog exposes colored B Reverb metadata');
 native.reverb={enabled:true,preset:5,values:[1,.5,2.5,1.8,5500,.04],room:'hall'};
 context.snapshot.drones.push({id:2,name:'Room',signalChain:'B',chain:structuredClone(native)});
 const reverbTarget=context.fx.droneFxTarget(2,reverbMeta,mount);
 const reverbState=reverbTarget.state();
 assert.equal(reverbState.engine,'convolution');assert.equal(reverbState.preset,'hall');assert.equal(reverbState.room,'hall');
 assert.equal(reverbState.enabled,true);assert.equal(reverbState.values.duration,2.5);
 assert.equal(JSON.stringify(reverbState.plate),'{}','drone Reverb exposes an empty Machine plate surface');
 assert.equal(reverbTarget.capabilities.machineEngine,false,'drone Reverb disables Machine engine');
 const badEngine=await context.fx.droneFxRequest(2,reverbMeta,'engine',{engine:'machine'});
 assert.equal(badEngine.ok,false);assert(badEngine.error.includes('convolution engine only'));
 const presetReply=await context.fx.droneFxRequest(2,reverbMeta,'preset',{preset:'hall'});
 assert.equal(presetReply.ok,true);
 const presetRequest=requests.at(-1);
 assert.equal(presetRequest.action,'chainSet');assert.equal(presetRequest.effect,'reverb');assert.equal(presetRequest.preset,'hall');
 const valueReply=await context.fx.droneFxRequest(2,reverbMeta,'set',{parameter:'mix',value:0.6});
 assert.equal(valueReply.ok,true);
 const valueRequest=requests.at(-1);
 assert.equal(valueRequest.action,'chainSet');assert.equal(valueRequest.effect,'reverb');
 assert.deepEqual(Array.from(valueRequest.values),[1,0.6,2.5,1.8,5500,0.04],'Reverb control edit preserves all six stored values');
 const engineReply=await context.fx.droneFxRequest(2,reverbMeta,'engine',{engine:'convolution'});
 assert.equal(engineReply.ok,true);assert.equal(requests.at(-1).engine,'convolution');

 // Fresh-default first-click regression: no chain-field typing/materialization
 // first. Production links and adapter carry the canonical displayed order for
 // checkbox and regular panel edits, keep all rows/count intact and update native
 // state through accepted/polled snapshots.
 const canonical='QCATFODBVKZG';
 const resetChain=()=>({order:canonical,
  equalizer:{enabled:false,preset:0,values:Array(24).fill(0)},
  compressor:{enabled:false,preset:0,values:[-16,4,10,.01,.15,2,1]},
  delay:{enabled:false,preset:0,values:[.375,4,3000,.4,0,.8,0],repeatMode:'feedback',repeatCount:1},
  reverb:{enabled:false,preset:0,engine:'convolution',room:'studio',values:[1,.15,1.2,1.8,20000,0]},
  dusk:{enabled:false,preset:0,values:Array(8).fill(0)},
  zigZ:{enabled:false,preset:0,values:Array(3).fill(0)},
  griz:{enabled:false,preset:0,values:Array(9).fill(0)},
  drives:[{enabled:false,preset:0,values:[40,.5,4000,.8,1]},{enabled:false,preset:0,values:[8,0,6000,.9,1]},{enabled:false,preset:0,values:[45,0,3000,.5,1]}]});
 const expectedLabels=['eQ','Comp','A','disTr','Fuzz','Odrv','Dlay','revB','V','dusK','zigZ','Griz'];
 const linkState=()=>({count:linkRow.children.length,labels:linkRow.children.map(h=>h.children[1].textContent),
  checkboxes:linkRow.children.map(h=>h.children[0]).filter(t=>t.dataset.droneFx)});
 const paintFresh=()=>{linkRow.dataset.order='';linkRow.replaceChildren();
  context.fx.renderDroneLinks(context.snapshot.drones[0],sourceRow);return linkState();};
 native=resetChain();revision=20;requests.length=0;errors.length=0;
 context.snapshot.drones[0]={id:0,name:'Fresh',signalChain:canonical,chain:structuredClone(native),chainRevision:revision};
 context.fx.renderDroneFx(context.snapshot.drones[0]);
 let defaults=paintFresh();
 assert.equal(defaults.count,12,'fresh default renders every canonical chain position');
 assert.deepEqual(defaults.labels,expectedLabels,'fresh default link labels and order match the shared catalog');
 assert.equal(defaults.checkboxes.length,10,'fresh default exposes ten supported drone effect checkboxes');
 assert(defaults.checkboxes.every(t=>!t.disabled&&!t.checked),'fresh default checkboxes start enabled and neutral');
 const qToggle=defaults.checkboxes.find(t=>t.dataset.droneFx==='Q');
 qToggle.checked=true;
 await qToggle.listeners.change();
 const firstClick=requests.filter(r=>r.action==='chainSet').at(-1);
 assert.equal(firstClick.effect,'equalizer');
 assert.equal(firstClick.enabled,true);
 assert.equal(firstClick.order,canonical,'first checkbox edit carries the canonical per-track order');
 assert.equal(native.order,canonical,'first checkbox edit never clears the native order');
 assert.equal(native.equalizer.enabled,true);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].signalChain=canonical;
 context.snapshot.drones[0].chain=structuredClone(native);
 defaults=paintFresh();
 assert.equal(defaults.count,12,'first click retains all canonical link rows');
 assert.deepEqual(defaults.labels,expectedLabels,'first click retains all link labels/count');
 assert.equal(defaults.checkboxes.find(t=>t.dataset.droneFx==='Q').checked,true,'first click checkbox reflects native enabled state after poll');
 const qHolder=linkRow.children.find(h=>h.children[1].dataset.droneFxLink==='Q');
 qHolder.children[1].listeners.click();
 assert.equal(context.equalizer.selected,'drone-0');
 const eqPanel=panels.filter(p=>p.key==='eq'&&!p.destroyed).at(-1);
 assert(eqPanel&&eqPanel.module.revealed,'drone EQ link opens the named regular panel');
 requests.length=0;
 await eqPanel.target.dispatch('enable',{enabled:false});
 assert.equal(requests.at(-1).action,'chainSet');
 assert.equal(requests.at(-1).order,canonical,'regular panel edit carries the target order');
 assert.equal(native.order,canonical);
 assert.equal(native.equalizer.enabled,false);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].chain=structuredClone(native);
 defaults=paintFresh();
 const qAgain=defaults.checkboxes.find(t=>t.dataset.droneFx==='Q');
 assert.equal(qAgain.checked,false,'panel disable is reflected in the shared checkbox');
 requests.length=0;
 qAgain.checked=true;
 await qAgain.listeners.change();
 assert.equal(requests.at(-1).order,canonical);
 assert.equal(native.order,canonical);assert.equal(native.equalizer.enabled,true);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].chain=structuredClone(native);
 defaults=paintFresh();
 const qOff=defaults.checkboxes.find(t=>t.dataset.droneFx==='Q');
 assert.equal(qOff.checked,true);
 requests.length=0;
 qOff.checked=false;
 await qOff.listeners.change();
 assert.equal(requests.at(-1).order,canonical);
 assert.equal(native.order,canonical);assert.equal(native.equalizer.enabled,false);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].chain=structuredClone(native);
 assert.equal(paintFresh().count,12,'disable toggle keeps all canonical link rows');
 // Custom order: first effect click carries the custom order verbatim.
 native=resetChain();native.order='CQ';revision=21;requests.length=0;
 context.snapshot.drones[0]={id:0,name:'Fresh',signalChain:'CQ',chain:structuredClone(native),chainRevision:revision};
 context.fx.renderDroneFx(context.snapshot.drones[0]);
 const customLinks=paintFresh();
 assert.deepEqual(customLinks.labels,['Comp','eQ'],'custom order renders only its exact link labels');
 const cToggle=customLinks.checkboxes.find(t=>t.dataset.droneFx==='C');
 cToggle.checked=true;
 await cToggle.listeners.change();
 assert.equal(requests.at(-1).effect,'compressor');
 assert.equal(requests.at(-1).order,'CQ','custom-order first click carries the custom order');
 assert.equal(native.order,'CQ');assert.equal(native.compressor.enabled,true);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].chain=structuredClone(native);
 const customAfter=paintFresh();
 assert.deepEqual(customAfter.labels,['Comp','eQ'],'custom order link row survives first click');
 assert.equal(customAfter.checkboxes.find(t=>t.dataset.droneFx==='C').checked,true);
 // Legacy v4 saved state: displayed signalChain canonical but native Chain
 // order still empty. First checkbox and regular panel edits heal the native
 // order from the revision-matched display and retain every canonical link.
 native=resetChain();native.order='';revision=23;requests.length=0;errors.length=0;
 context.snapshot.drones[0]={id:0,name:'Legacy',signalChain:canonical,chain:structuredClone(native),chainRevision:revision};
 context.fx.renderDroneFx(context.snapshot.drones[0]);
 let legacyLinks=paintFresh();
 assert.equal(legacyLinks.count,12,'legacy saved default still renders every canonical link');
 assert.deepEqual(legacyLinks.labels,expectedLabels,'legacy saved default displays canonical link order');
 const legacyToggle=legacyLinks.checkboxes.find(t=>t.dataset.droneFx==='Q');
 legacyToggle.checked=true;
 await legacyToggle.listeners.change();
 assert.equal(requests.at(-1).effect,'equalizer');
 assert.equal(requests.at(-1).order,canonical,'legacy first checkbox edit heals native order from displayed canonical order');
 assert.equal(native.order,canonical,'legacy first checkbox edit never clears native order');
 assert.equal(native.equalizer.enabled,true);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].signalChain=canonical;
 context.snapshot.drones[0].chain=structuredClone(native);
 legacyLinks=paintFresh();
 assert.equal(legacyLinks.count,12,'legacy healed default keeps all canonical links after checkbox edit');
 const legacyPanel=panels.filter(p=>p.key==='eq'&&!p.destroyed).at(-1);
 requests.length=0;
 await legacyPanel.target.dispatch('enable',{enabled:false});
 assert.equal(requests.at(-1).action,'chainSet');
 assert.equal(requests.at(-1).order,canonical,'legacy regular panel edit keeps canonical order');
 assert.equal(native.order,canonical);assert.equal(native.equalizer.enabled,false);
 context.snapshot.drones[0].chainRevision=revision;
 context.snapshot.drones[0].chain=structuredClone(native);
 legacyLinks=paintFresh();
 assert.equal(legacyLinks.count,12,'legacy healed default keeps all canonical links after panel edit');
 assert.equal(legacyLinks.checkboxes.find(t=>t.dataset.droneFx==='Q').checked,false);
 // A newer external clear must win over the stale displayed signalChain.
 const staleBefore=requests.length;
 native.order='';revision+=1;
 const staleLegacyReply=await legacyPanel.target.dispatch('enable',{enabled:true});
 assert.equal(staleLegacyReply.ok,false,'stale legacy display is rejected after an external chain revision');
 assert.equal(native.order,'','stale legacy display cannot revive an externally cleared chain');
 assert.equal(requests.slice(staleBefore).filter(r=>r.action==='chainSet').length,0,
  'stale legacy edit issues no chainSet with a revived order');
 // Explicit empty remains empty: no fallback default rows/checkbox.
 native=resetChain();native.order='';revision=22;requests.length=0;
 context.snapshot.drones[0]={id:0,name:'Empty',signalChain:'',chain:structuredClone(native),chainRevision:revision};
 context.fx.renderDroneFx(context.snapshot.drones[0]);
 const emptyLinks=paintFresh();
 assert.equal(emptyLinks.count,0,'explicit empty chain renders no fallback effect links');
 assert.equal(emptyLinks.checkboxes.length,0,'explicit empty chain renders no effect checkboxes');
 assert.equal(requests.filter(r=>r.action==='chainSet').length,0,'explicit empty chain poll issues no default-order command');
 console.log('PASS: production drone FX order/membership, colored regular links, named scope, return navigation, serialized exact-target edits, stored-index mapping, delay repeats, convolution Reverb controls/preset/engine and external-owner rejection');
 console.log('PASS: fresh-default first-click drill keeps canonical/custom/empty orders through checkbox and panel edits with links/count/navigation intact');
 console.log('PASS: legacy v4 signalChain canonical with empty Chain order heals canonical order through first checkbox and panel edits preserving links');
})().then(async()=>{
 const root=path.resolve(__dirname,'..');
 const make=()=>({children:[],dataset:{},style:{},listeners:{},className:'',id:'',textContent:'',value:'',checked:false,disabled:false,title:'',type:'',htmlFor:'',min:'',max:'',step:'',
  append(...nodes){for(const node of nodes)this.children.push(node);},
  add(option){this.children.push(option);},
  addEventListener(name,fn){this.listeners[name]=fn;},
  setAttribute(name,value){this[name]=value;},
  getAttribute(name){return this[name]??null;}
 });
 const document={activeElement:null,createElement:tag=>{const element=make();if(tag==='canvas')element.getContext=()=>({});return element;},createTextNode:text=>({textContent:String(text)}),querySelector:()=>null};
 const window={addEventListener(){},AionMidiSliderEdit:class{constructor(element){this.element=element;}update(value){this.element.value=value;}}};
 const context={window,document,Option:function(text,value){const option=make();option.textContent=String(text);option.value=String(value);return option;},console,Promise};
 vm.createContext(context);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/drive.js'),'utf8'),context);
 const controls=[
  {name:'drive',index:0,initial:8,min:0,max:50,step:1},
  {name:'tone',index:2,initial:6000,min:100,max:10000,step:10},
  {name:'volume',index:3,initial:.9,min:0,max:1.5,step:.01},
  {name:'mix',index:4,initial:1,min:0,max:1,step:.01}];
 const target={
  variant:{name:'overdrive',code:'O',color:'red'},document,id:name=>name,mount:make(),kind:'loop',key:'overdrive',
  state:()=>({enabled:true,preset:'',values:{drive:8,tone:6000,volume:.9,mix:1}}),
  ready:()=>true,identity:()=>'1:1',label:()=>'Drone 2 — Overdrive (O)',
  dispatch:()=>Promise.resolve({ok:true}),toggle:()=>Promise.resolve({ok:true}),
  midiBound:()=>false,syncField:()=>true
 };
 context.window.AionDrivePanel({target,rpc:async()=>({ok:true,schema:1,controls,presets:['Clean Boost']}),current:()=>({generation:1}),notify(){}});
 for(let n=0;n<8&&!context.window.AionEffectUiSchemas?.overdrive;n++)await Promise.resolve();
 const schema=context.window.AionEffectUiSchemas.overdrive;
 assert.deepEqual(Array.from(schema.names),['drive','tone','volume','mix']);
 assert.deepEqual(Array.from(schema.indices),[0,2,3,4],'regular Drive panel preserves native stored control indices');
 console.log('PASS: regular Drive panel schema records native stored indices so overdrive controls do not write the skipped slot');
 // Shared return-navigation helper used by loop, input and drone panels.
 {
  const makeNode=tag=>{const node={tag,children:[],dataset:{},style:{},listeners:{},textContent:'',append(...nodes){for(const n of nodes){this.children.push(n);n.parent=this;}},remove(){if(this.parent){const i=this.parent.children.indexOf(this);if(i>=0)this.parent.children.splice(i,1);}},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);},setAttribute(name,value){this[name]=String(value);},getAttribute(name){return this[name]??null;},querySelector(selector){if(selector==='[data-fx-return]')return this.children.find(child=>child.dataset.fxReturn)||null;return null;}};return node;};
  const clicks=[];
  const tabs=[0,1,2,3,4].map(index=>({click(){clicks.push(index);}}));
  const sticky={getBoundingClientRect:()=>({height:32})};
  const document={createElement:tag=>makeNode(tag),querySelectorAll:selector=>selector==='.main-tab-btn'?tabs:null,querySelector:selector=>selector==='.sticky-top'?sticky:null};
  const context={window:{},document,console,Array,Math,Object,String};
  vm.createContext(context);
  vm.runInContext(fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8'),context);
  const nav=context.window.AionFxNavigation;
  const workspace=(id,active)=>({id,classList:{contains:name=>name==='active'&&active}});
  const source={style:{},closest:selector=>selector==='.workspace-panel'?workspace('ws-drone',false):null,scrollIntoView(options){this.revealOptions=options;}};
  const module=makeNode('div');module.header=makeNode('div');module.querySelector=selector=>selector==='.module-header'?module.header:null;
  nav.reveal(source);
  assert.deepEqual(clicks,[1],'returning to a source outside ws-loops activates the matching main workspace tab');
  assert.equal(source.style.scrollMarginTop,'48px','source reveal offsets by the sticky header height');
  assert.equal(source.revealOptions.block,'start','source reveal aligns the exact source at the top');
  nav.addReturn(module,()=>source,'Return to Night');
  assert.equal(module.header.children.length,1,'regular effect module gains one return-to-source control');
  const back=module.header.children[0];
  assert.equal(back.textContent,'BACK TO TRACK');assert.equal(back['aria-label'],'Return to Night');
  let stopped=false;source.revealOptions=null;
  back.listeners.click[0]({stopPropagation(){stopped=true;}});
  assert(stopped&&source.revealOptions,'return button does not bubble and reveals its exact source');
  nav.addReturn(module,()=>source,'Return to Renamed Drone');
  assert.equal(module.header.children.length,1,'repeated updates keep one return button');
  assert.equal(back['aria-label'],'Return to Renamed Drone','renamed source updates the return label');
  const loopSource={style:{},closest:selector=>selector==='.workspace-panel'?workspace('ws-loops',true):null,scrollIntoView(){this.revealed=true;}};
  const beforeClicks=clicks.length;nav.reveal(loopSource);
  assert.equal(clicks.length,beforeClicks,'revealing a source already in the active workspace does not click tabs');
  assert.equal(loopSource.revealed,true,'active-workspace source still scrolls into view');
  let inputsShown=0;context.window.AionInputsPlugins={showInputsSubtab(){++inputsShown;}};
  const inputSource={style:{},closest:selector=>selector==='.workspace-panel'?workspace('ws-inputs-plugins',false):null,scrollIntoView(options){this.revealOptions=options;}};
  nav.reveal(inputSource);
  assert.equal(clicks.at(-1),4,'returning to an input activates the Inputs & Plugins workspace tab');
  assert.equal(inputsShown,1,'returning to an input selects the Inputs sub-tab');
  console.log('PASS: shared return navigation switches exact workspace, offsets sticky header, reveals source, stays idempotent and tracks renamed labels');
 }
}).then(async()=>{
 const root=path.resolve(__dirname,'..');
 const text=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 assert(text.includes('<select data-drone-chain-preset style="font-size:10px;width:80px;" aria-label="Drone FX Chain Preset" title="Load chain order only; keep current effect settings"><option value="">-- CHAIN --</option></select>'),'drone card selector is enabled with its existing placeholder and order-only title');
 assert(!text.includes('FX chain presets are not available in the native build'),'drone selector no longer advertises chain presets unavailable');
 assert(text.includes("const chainPreset = root.querySelector('[data-drone-chain-preset]');"),'drone cards bind the production chain preset selector');
 assert(text.includes("select.value = '';")&&text.includes('applyDroneChainPreset(id, value);'),'drone chain preset choice resets to placeholder and dispatches through the production preset path');
 assert(text.includes('syncDroneChainPresetOptions(entry.chainPreset, presetCatalog);'),'drone refresh populates the shared catalog');
 assert(text.includes('data-drone-export')&&!text.includes("unavailable('WAV'"),'drone card enables only the existing WAV control for dry/wet export');
 assert(text.includes("root.querySelector('[data-drone-export]').addEventListener('click'")&&text.includes('requestDroneExport(id);'),'drone card WAV control dispatches through the shared native export request');
  assert(text.includes('id="droneSoloBtn_${d.id}"')&&text.includes('data-drone-solo="${d.id}"')&&text.includes('aria-pressed="false">SOLO</button>'),'drone card reuses the existing SOLO button control and label');
  assert(text.includes("root.querySelector('[data-drone-solo]')")&&text.includes('toggleSolo(id);'),'drone card SOLO binds to the shared native drone solo command');
  assert(text.includes("action: 'solo'")&&text.includes('generation: snapshot.generation'),'native drone solo request carries the command generation fence');
 const makeOption=tag=>({tag,children:[],dataset:{},style:{},listeners:{},textContent:'',value:'',title:'',disabled:false,
  append(...nodes){for(const node of nodes){this.children.push(node);node.parent=this;}},
  replaceChildren(...nodes){this.children=[];for(const node of nodes){this.children.push(node);node.parent=this;}},
  addEventListener(name,fn){(this.listeners[name]??=[]).push(fn);},
  setAttribute(name,value){this[name]=String(value);},getAttribute(name){return this[name]??null;},
  closest(){return null;},querySelector(){return null;},querySelectorAll(){return [];}});
 const document={activeElement:null,createElement:makeOption,getElementById:()=>null,querySelector:()=>null};
 const chain=()=>({order:'',equalizer:{enabled:false,preset:0,values:Array(24).fill(0)},compressor:{enabled:false,preset:0,values:Array(7).fill(0)},delay:{enabled:false,preset:0,values:[.3,4,3000,.4,0,.8,0],repeatMode:'feedback',repeatCount:1},drives:[{enabled:false,preset:0,values:[8,0,6000,.9,1]},{enabled:false,preset:0,values:[8,0,6000,.9,1]},{enabled:false,preset:0,values:[8,0,6000,.9,1]}],dusk:{enabled:false,preset:0,values:Array(8).fill(0)},zigZ:{enabled:false,preset:0,values:Array(3).fill(0)},griz:{enabled:false,preset:0,values:Array(9).fill(0)}});
 const presetSnapshot=renamed=>({generation:7,audioReady:true,drones:[{id:0,name:'Night',signalChain:'',chain:chain()}],
  chainPresets:[
   {kind:'factory',name:'Master Glue',order:'QCG'},
   {kind:'factory',name:'Vocal Air',order:'CQATFODBVKZG'},
   {kind:'factory',name:'Future Repeat',order:'QCGQ'},
   {kind:'factory',name:'Future Unknown',order:'QX'},
   {kind:'user',id:9,name:renamed?'Renamed User':'User Supported',order:'QC'}],
  mixer:{chainPresets:[
   {id:9,name:renamed?'Renamed User':'User Supported',order:'QC'},
   {id:10,name:'User Unsupported Position',order:'BQ'},
   {id:11,name:'User Repeated',order:'QQ'},
   {id:12,name:'User Custom',order:'QX'}]}});
 let snapshot=presetSnapshot(false);
 let rpcHandler=async request=>({ok:false,error:'unexpected '+request.action});
 const requests=[],errors=[];
 const context={window:{},document,console,Promise,Map,Set,Number,JSON,Array,Object,String,Math,
  get snapshot(){return snapshot;},alive:true,enabled:()=>true,
  current:id=>snapshot.drones[id],notify:message=>errors.push(String(message)),
  model:{modelNames:['Analog','Kick','Snare','Metal','Texture','Natural'],
   normalizeModel:value=>{if(typeof value==='string'){const i=['Analog','Kick','Snare','Metal','Texture','Natural'].findIndex(n=>n.toLowerCase()===value.trim().toLowerCase());if(i>=0)return i;}const n=Number(value);return Number.isInteger(n)&&n>=0&&n<6?n:0;}},
  equalizer:{registerScope(){},selectScope(){return true;}},
  rpc:request=>{requests.push(JSON.parse(JSON.stringify(request)));return rpcHandler(request);}};
 vm.createContext(context);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8'),context);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/reverb.js'),'utf8'),context);
 const begin=text.indexOf('            const current = id => snapshot?.drones?.[id];',text.indexOf('function createDroneUi()'));
 const end=text.indexOf('            const slider =',begin);
 assert(begin>=0&&end>begin);
 vm.runInContext(text.slice(begin,end)+'\nthis.presetFx={send,togglePlay,setVolume,toggleMute,toggleSolo,setDroneModel,restoreDroneSynthPresetSelection,droneFxRequest,droneChainPresetCatalog,syncDroneChainPresetOptions,applyDroneChainPreset,droneFxByLetter,droneSynthPresetCatalog,syncDroneSynthPresetOptions,applyDroneSynthPreset,clearDroneSynthPreset,noteParamRevision,currentParamRevision,paramRevisions,droneUserPresetCatalog,saveDroneSynthPreset,applyDroneUserSynthPreset,renameDroneUserSynthPreset,promptSaveDroneSynthPreset,promptLoadDroneSynthPreset,promptRenameDroneSynthPreset,selectPresetOption,noteUserPresetRevision,currentUserPresetRevision,droneExportFilename,droneExportRequest,requestDroneExport};',context);
 const api=context.presetFx;
 const catalog=api.droneChainPresetCatalog(snapshot);
 const byValue=Object.fromEntries(catalog.map(entry=>[entry.value,entry]));
 assert.equal(catalog.filter(entry=>entry.value==='user:9').length,1,'shared mixer/top-level user entry appears once');
 assert.equal(byValue['factory:Master Glue'].disabled,false,'supported factory preset stays applicable');
 assert.equal(byValue['factory:Vocal Air'].disabled,true,'factory preset with unsupported A/V is disabled honestly');
 assert(byValue['factory:Vocal Air'].title.includes('A/V')&&!byValue['factory:Vocal Air'].title.includes('B'),'inapplicable factory title names only still-unsupported letters');
 assert.equal(byValue['factory:Future Repeat'].disabled,true,'malformed repeated factory order is disabled');
 assert.equal(byValue['factory:Future Unknown'].disabled,true,'malformed unknown factory order is disabled');
 assert.equal(byValue['user:9'].disabled,false,'supported user preset stays applicable');
 assert.equal(byValue['user:10'].disabled,false,'user preset using now-supported B remains native-applicable');
 assert(byValue['user:10'].title.includes('User chain preset'));
 assert.equal(byValue['user:11'].disabled,true,'repeated user order is disabled');
 assert.equal(byValue['user:12'].disabled,true,'custom-letter user order is disabled');
 const select=makeOption('select');
 assert.equal(api.syncDroneChainPresetOptions(select,catalog),true);
 assert.equal(select.children[0].textContent,'-- CHAIN --');assert.equal(select.children[0].value,'');assert.equal(select.children[0].disabled,false);
 assert.equal(select.children.length,catalog.length+1);
 assert.equal(select.children.find(o=>o.value==='factory:Vocal Air').disabled,true);
 assert.equal(api.syncDroneChainPresetOptions(select,catalog),false,'unchanged catalog leaves options in place');
 snapshot=presetSnapshot(true);
 const renamed=api.droneChainPresetCatalog(snapshot);
 assert.equal(api.syncDroneChainPresetOptions(select,renamed),true,'renamed catalog refreshes labels');
 assert.equal(select.children.find(o=>o.value==='user:9').textContent,'[CHAIN] Renamed User');
 const reloadedSelect=makeOption('select');
 assert.equal(api.syncDroneChainPresetOptions(reloadedSelect,renamed),true);
 assert.deepEqual(reloadedSelect.children.map(o=>[o.value,o.disabled]),select.children.map(o=>[o.value,o.disabled]),'editor reload rebuilds the same stable user IDs and applicability');
 let pending=[];
 rpcHandler=request=>new Promise((resolve,reject)=>pending.push({request,resolve,reject}));
 const waitPending=async action=>{
  for(let n=0;n<20&&!pending.length;++n)await Promise.resolve();
  assert(pending.length,'pending '+action+' request');
  const item=pending.shift();
  assert.equal(item.request.action,action);
  return item;
 };
 requests.length=0;errors.length=0;
 const nativeReply=(order,revision)=>({ok:true,chain:{...chain(),order},chainRevision:revision});
 const first=api.applyDroneChainPreset(0,'factory:Master Glue');
 const second=api.applyDroneChainPreset(0,'user:10');
 let item=await waitPending('chainGet');
 assert.equal(requests.length,1,'second rapid choice waits for the first serialized read');
 item.resolve({ok:true,chain:chain(),chainRevision:1});
 item=await waitPending('chainPreset');
 assert.deepEqual(JSON.parse(JSON.stringify(item.request)),{operation:'drone',action:'chainPreset',id:0,preset:'Master Glue',expectedRevision:1});
 item.resolve(nativeReply('QCG',2));
 await first;
 item=await waitPending('chainGet');
 item.resolve({ok:true,chain:{...chain(),order:'QCG'},chainRevision:2});
 item=await waitPending('chainPresetById');
 assert.deepEqual(JSON.parse(JSON.stringify(item.request)),{operation:'drone',action:'chainPresetById',id:0,presetId:10,expectedRevision:2});
 item.resolve(nativeReply('BQ',3));
 const secondReply=await second;
 assert.equal(secondReply.ok,true);
 assert.deepEqual(requests.map(r=>r.action),['chainGet','chainPreset','chainGet','chainPresetById'],'rapid choices dispatch exactly two ordered read/edit pairs');
 const stale=api.applyDroneChainPreset(0,'user:10');
 item=await waitPending('chainGet');
 item.resolve({ok:true,chain:{...chain(),order:'BQ'},chainRevision:4});
 const staleReply=await stale;
 assert.equal(staleReply.ok,false);
 assert(staleReply.error.includes('Drone FX changed'));
 assert.equal(requests.length,5,'stale revision rejects before sending a chain preset command');
 assert.equal(requests.at(-1).action,'chainGet');
 assert(errors.at(-1).includes('Drone FX changed'),'stale owner mismatch surfaces status feedback');
 const recovery=api.applyDroneChainPreset(0,'user:10');
 item=await waitPending('chainGet');
 item.resolve({ok:true,chain:{...chain(),order:'BQ'},chainRevision:4});
 item=await waitPending('chainPresetById');
 assert.equal(item.request.expectedRevision,4,'fresh recovery reads the external revision');
 item.resolve(nativeReply('BQ',5));
 assert.equal((await recovery).ok,true,'stale cache clears and next selection recovers');
 const rejected=api.applyDroneChainPreset(0,'user:10');
 item=await waitPending('chainGet');item.resolve({ok:true,chain:{...chain(),order:'BQ'},chainRevision:5});
 item=await waitPending('chainPresetById');item.resolve({ok:false,error:'Unknown chain preset'});
 const rejectedReply=await rejected;
 assert.equal(rejectedReply.ok,false);assert.equal(rejectedReply.error,'Unknown chain preset');
 assert(errors.at(-1).includes('Unknown chain preset'),'native rejection surfaces status feedback');
 assert.equal(snapshot.drones[0].signalChain,'','rejected recall leaves authoritative chain display unchanged');
 assert.equal(snapshot.drones[0].chain.order,'','rejected recall leaves snapshot chain untouched');
 const beforeNoop=requests.length;
 const disabledReply=await api.applyDroneChainPreset(0,'factory:Vocal Air');
 assert.equal(disabledReply.ok,false);assert(disabledReply.error.includes('A/V'));
 assert(!disabledReply.error.includes('B'),'B Reverb is no longer reported unsupported on drones');
 assert.equal(requests.length,beforeNoop,'disabled factory preset sends no command');
 assert(errors.at(-1).includes('A/V'),'disabled preset rejection surfaces its honest reason');
 const unknownReply=await api.applyDroneChainPreset(0,'bogus');
 assert.equal(unknownReply.ok,false);assert.equal(requests.length,beforeNoop,'unknown preset sends no command');
 console.log('PASS: drone card FX CHAIN preset selector shares factory/user catalog with honest disabled applicability, stable user IDs, placeholder reset, ordered revision-fenced factory/user recall, stale/rejection rollback and reload persistence');

 // Factory drone synth preset selector: single shared catalog snapshot, honest
 // older/unknown state, exact expiry/revision-fenced requests, rapid ordering,
 // fail-closed rejection and placeholder preservation.
 const synthCatalogFixture=[
  {name:'Init',group:'Ambient/Drone',params:{cutoff:1200,filterType:'lowpass'},available:true},
  {name:'Cold Bass',group:'Bass/Lead',params:{volume:.5,fmAmt:0},available:true},
  {name:'Broken Circuit',group:'FX/Other',params:{envMod:-1000,lfoRate:45},available:true},
  {name:'Future Unsupported',group:'FX/Other',params:{cutoff:20},available:false,reason:'Unsupported factory preset parameter cutoff'},
  {name:'Init',group:'Ambient/Drone',params:{cutoff:1},available:true},
  {name:'Broken Entry',params:null,available:true}
 ];
 const synthSnapshot=(selected={})=>({generation:7,audioReady:true,
  drones:[{id:0,name:'Night',synthPreset:selected.preset??'',chain:chain(),params:{cutoff:1200}}],
  dronePresets:synthCatalogFixture,droneParamRevisions:[4]});
 snapshot=synthSnapshot();
 const synthEntries=api.droneSynthPresetCatalog(snapshot);
 assert.equal(synthEntries.length,4,'duplicate/malformed catalog entries are ignored');
 assert.equal(JSON.stringify(synthEntries.map(entry=>entry.name)),JSON.stringify(['Init','Cold Bass','Broken Circuit','Future Unsupported']));
 assert.equal(synthEntries.find(entry=>entry.value==='Future Unsupported').available,false);
 assert(synthEntries.find(entry=>entry.value==='Future Unsupported').title.includes('Unsupported factory preset parameter cutoff'));
 assert.equal(synthEntries.find(entry=>entry.value==='Init').available,true);
 const presetSelect=makeOption('select');
 assert.equal(api.syncDroneSynthPresetOptions(presetSelect,synthEntries,''),true);
 assert.equal(presetSelect.disabled,false);
 assert.equal(presetSelect.title,'Recall a drone synth preset (synth parameters only; notes, chain and transport stay)');
 const flattenPresetOptions=select=>select.children.flatMap(child=>child.tag==='optgroup'?child.children:[child]);
 assert.equal(presetSelect.children[0].textContent,'-- PRESET --');assert.equal(presetSelect.children[0].value,'');assert.equal(presetSelect.children[0].disabled,false);
 assert.deepEqual(presetSelect.children.slice(1).map(group=>[group.tag,group.label,group.children.map(option=>option.value)]),
  [['optgroup','Ambient/Drone',['Init']],['optgroup','Bass/Lead',['Cold Bass']],['optgroup','FX/Other',['Broken Circuit','Future Unsupported']]],
  'factory preset catalog renders real optgroups in native catalog group order');
 assert.equal(flattenPresetOptions(presetSelect).length,synthEntries.length+1);
 assert.equal(flattenPresetOptions(presetSelect).find(option=>option.value==='Future Unsupported').disabled,true);
 assert.equal(presetSelect.value,'');
 api.syncDroneSynthPresetOptions(presetSelect,synthEntries,'');
 assert.equal(presetSelect.children.length,4,'unchanged catalog keeps the same optgroup nodes');
 const unknownSelect=makeOption('select');
 api.syncDroneSynthPresetOptions(unknownSelect,synthEntries,'Future User Preset');
 const savedOption=flattenPresetOptions(unknownSelect).find(option=>option.value==='Future User Preset');
 assert(savedOption&&savedOption.disabled&&savedOption.textContent==='[SAVED] Future User Preset','unknown saved preset name is shown honestly');
 assert.equal(unknownSelect.value,'Future User Preset');
 // Model-aware catalogs keep native catalog group metadata and order:
 // analog groups stay intact, model presets group by model, user presets last.
 const modeledSnapshot={generation:7,dronePresets:[
  {name:'Init',group:'Ambient/Drone',model:0,params:{model:'analog'},available:true},
  {name:'Cold Bass',group:'Bass/Lead',model:0,params:{model:'analog'},available:true},
  {name:'Sub Kick',group:'Kick',model:1,params:{model:'kick'},available:true},
  {name:'Noise Snare',group:'Snare',model:2,params:{model:'snare'},available:true},
  {name:'Anvil Strike',group:'Metal',model:3,params:{model:'metallic'},available:true},
  {name:'Granular Storm',group:'Texture',model:4,params:{model:'texture'},available:true},
  {name:'Hand Drum',group:'Natural',model:5,params:{model:'natural'},available:true}],
  droneUserPresets:[{id:1,name:'My Kick',model:1},{id:2,name:'My Lead',model:0},{id:3,name:'My Texture',model:4},{id:4,name:'My Natural',model:5}]};
 const plainValue=value=>JSON.parse(JSON.stringify(value));
 const analogModeled=api.droneSynthPresetCatalog(modeledSnapshot,{model:0});
 assert.deepEqual(plainValue(analogModeled.map(entry=>[entry.value,entry.group,entry.model])),
  [['Init','Ambient/Drone',0],['Cold Bass','Bass/Lead',0],['My Lead','User/Other',0]],
  'analog model catalog filters model presets and lists User/Other last');
 const kickModeled=api.droneSynthPresetCatalog(modeledSnapshot,{model:1});
 assert.deepEqual(plainValue(kickModeled.map(entry=>[entry.value,entry.group,entry.kind])),
  [['Sub Kick','Kick','factory'],['My Kick','User/Other','user']],
  'Kick model catalog contains Kick factory presets then Kick user presets');
 const naturalModeled=api.droneSynthPresetCatalog(modeledSnapshot,{model:5});
 assert.deepEqual(plainValue(naturalModeled.map(entry=>[entry.value,entry.group,entry.kind])),
  [['Hand Drum','Natural','factory'],['My Natural','User/Other','user']],
  'Natural model catalog contains Natural factory presets then Natural user presets');
 const allModeled=api.droneSynthPresetCatalog(modeledSnapshot);
 assert.deepEqual(plainValue([...new Set(Array.from(allModeled,entry=>entry.group))]),
  ['Ambient/Drone','Bass/Lead','Kick','Snare','Metal','Texture','Natural','User/Other'],
  'full catalog preserves group order and appends user presets under User/Other');
 const modeledSelect=makeOption('select');
 api.syncDroneSynthPresetOptions(modeledSelect,allModeled,'My Texture');
 assert.deepEqual(plainValue(modeledSelect.children.map(child=>child.tag==='optgroup'?child.label:child.value)),
  ['','Ambient/Drone','Bass/Lead','Kick','Snare','Metal','Texture','Natural','User/Other']);
 assert.equal(modeledSelect.value,'My Texture');
 assert.equal(flattenPresetOptions(modeledSelect).find(option=>option.value==='My Texture').disabled,false,'user preset is selectable in User/Other');
 assert.equal(flattenPresetOptions(modeledSelect).find(option=>option.value==='My Natural').disabled,false,'Natural user preset is selectable in User/Other');
 const legacySelect=makeOption('select');
 assert.equal(api.droneSynthPresetCatalog({generation:7}).length,0,'missing catalog stays honestly unavailable');
 api.syncDroneSynthPresetOptions(legacySelect,[],'');
 assert.equal(legacySelect.disabled,true);assert(legacySelect.title.includes('unavailable'));
 requests.length=0;errors.length=0;
 let pendingSynth=[];
 rpcHandler=request=>new Promise((resolve,reject)=>pendingSynth.push({request,resolve,reject}));
 const waitSynth=async label=>{
  for(let n=0;n<20&&!pendingSynth.length;++n)await Promise.resolve();
  assert(pendingSynth.length,'pending '+label);
  return pendingSynth.shift();
 };
 const applyFirst=api.applyDroneSynthPreset(0,'Cold Bass');
 const firstItem=await waitSynth('synthPreset');
 assert.equal(firstItem.request.operation,'drone');
 assert.equal(firstItem.request.action,'synthPreset');
 assert.equal(firstItem.request.id,0);
 assert.equal(firstItem.request.preset,'Cold Bass');
 assert.equal(firstItem.request.expectedRevision,4);
 assert.equal(firstItem.request.generation,7);
 assert(Number.isInteger(firstItem.request.expiresAt)&&firstItem.request.expiresAt>Date.now()-50&&firstItem.request.expiresAt<=Date.now()+3000,'synth preset request carries a bounded expiry');
 const applySecond=api.applyDroneSynthPreset(0,'Broken Circuit');
 assert.equal(requests.length,1,'second rapid choice waits for the first serialized synth preset');
 firstItem.resolve({ok:true,preset:'Cold Bass',paramRevision:5});
 assert.equal((await applyFirst).ok,true);
 const secondItem=await waitSynth('second synthPreset');
 assert.equal(secondItem.request.preset,'Broken Circuit');
 assert.equal(secondItem.request.expectedRevision,5,'rapid next choice uses the updated parameter revision');
 secondItem.resolve({ok:true,preset:'Broken Circuit',paramRevision:6});
 assert.equal((await applySecond).ok,true);
 assert.deepEqual(requests.map(request=>request.action),['synthPreset','synthPreset'],'rapid choices dispatch exactly two ordered preset edits');
 assert.equal(api.currentParamRevision(0),6);
 const staleApply=api.applyDroneSynthPreset(0,'Init');
 const staleItem=await waitSynth('stale synthPreset');
 assert.equal(staleItem.request.expectedRevision,6);
 staleItem.resolve({ok:false,error:'Drone parameters changed; refresh state before retrying'});
 const staleSynthReply=await staleApply;
 assert.equal(staleSynthReply.ok,false);assert.equal(staleSynthReply.error,'Drone parameters changed; refresh state before retrying');
 assert(errors.at(-1).includes('Drone parameters changed'),'stale native rejection surfaces status feedback');
 assert.equal(api.currentParamRevision(0),6,'rejected write leaves the last accepted revision');
 const malformedApply=api.applyDroneSynthPreset(0,'Init');
 const malformedItem=await waitSynth('malformed synth reply');
 malformedItem.resolve({ok:true,preset:'Init'});
 const malformedSynthReply=await malformedApply;
 assert.equal(malformedSynthReply.ok,false);assert(malformedSynthReply.error.includes('revision'));
 assert.equal(api.currentParamRevision(0),6);
 const clearApply=api.clearDroneSynthPreset(0);
 const clearItem=await waitSynth('clear synth preset');
 assert.equal(clearItem.request.operation,'drone');
 assert.equal(clearItem.request.action,'synthPresetClear');
 assert.equal(clearItem.request.id,0);
 assert.equal(clearItem.request.expectedRevision,6);
 assert.equal(clearItem.request.generation,7);
 assert(Number.isInteger(clearItem.request.expiresAt));
 clearItem.resolve({ok:true,preset:'',paramRevision:6});
 assert.equal((await clearApply).ok,true);
 assert.equal(api.currentParamRevision(0),6);
 const beforeSynthNoop=requests.length;
 const disabledSynth=await api.applyDroneSynthPreset(0,'Future Unsupported');
 assert.equal(disabledSynth.ok,false);assert(disabledSynth.error.includes('Unsupported factory preset parameter cutoff'));
 const unknownSynth=await api.applyDroneSynthPreset(0,'Not A Preset');
 assert.equal(unknownSynth.ok,false);assert.equal(unknownSynth.error,'Unknown factory drone preset');
 assert.equal(requests.length,beforeSynthNoop,'unknown/disabled synth presets send no command');
 assert(errors.at(-1).includes('Unknown factory drone preset'));
 snapshot={generation:7,drones:[{id:0,name:'Night',params:{cutoff:1200}}],dronePresets:synthCatalogFixture};
 api.paramRevisions.clear();
 const missingRevision=await api.applyDroneSynthPreset(0,'Init');
 assert.equal(missingRevision.ok,false);assert(missingRevision.error.includes('revision unavailable'));
 assert.equal(requests.length,beforeSynthNoop,'missing revision fails before sending a command');
 snapshot=synthSnapshot();
 api.paramRevisions.clear();
 const changedGeneration=api.applyDroneSynthPreset(0,'Init');
 snapshot={...synthSnapshot(),generation:8};
 const changedReply=await changedGeneration;
 assert.equal(changedReply.ok,false);assert(changedReply.error.includes('Drone session changed'));
 assert.equal(requests.length,beforeSynthNoop,'generation change before dispatch sends no preset command');
 console.log('PASS: drone card PRST selector uses the shared snapshot catalog, keeps placeholder/unknown saved state honest and dispatches ordered expiry/revision-fenced recall with fail-closed status feedback');

 // User synth preset library: shared list/catalog, ordered save/apply with
 // both revisions, fail-closed rejected/malformed replies and prompt handling.
 snapshot={generation:9,audioReady:true,drones:[{id:0,name:'Night',synthPreset:'My Lead',params:{cutoff:333}}],
  droneParamRevisions:[11],droneUserPresetRevision:5,
  droneUserPresets:[{id:1,name:'My Lead'},{id:2,name:'Bright'},{id:1,name:'Dup'},{id:0,name:'Bad'},null,{id:3,name:''}]};
 const userEntries=api.droneUserPresetCatalog(snapshot);
 assert.equal(userEntries.length,2,'duplicate/zero/malformed user preset list entries are ignored');
 assert.deepEqual(JSON.parse(JSON.stringify(userEntries.map(entry=>[entry.id,entry.value,entry.name,entry.label]))),
  [[1,'1','My Lead','My Lead'],[2,'2','Bright','Bright']]);
 requests.length=0;errors.length=0;
 assert.equal(api.currentUserPresetRevision(),5);
 assert.equal(api.currentParamRevision(0),11);
 let pendingUser=[];
 rpcHandler=request=>new Promise((resolve,reject)=>pendingUser.push({request,resolve,reject}));
 const waitUser=async label=>{
  for(let n=0;n<20&&!pendingUser.length;++n)await Promise.resolve();
  assert(pendingUser.length,'pending '+label);
  return pendingUser.shift();
 };
 const rapidSave=api.saveDroneSynthPreset(0,'Night Patch');
 const saveItem=await waitUser('user preset save');
 assert.equal(saveItem.request.operation,'drone');
 assert.equal(saveItem.request.action,'userPresetSave');
 assert.equal(saveItem.request.id,0);
 assert.equal(saveItem.request.name,'Night Patch');
 assert.equal(saveItem.request.expectedRevision,11);
 assert.equal(saveItem.request.expectedLibraryRevision,5);
 assert.equal(saveItem.request.generation,9);
 assert(Number.isInteger(saveItem.request.expiresAt)&&saveItem.request.expiresAt>Date.now()-50&&saveItem.request.expiresAt<=Date.now()+3000);
 const rapidApply=api.applyDroneUserSynthPreset(0,2);
 assert.equal(requests.length,1,'rapid apply waits for the save reply');
 assert.equal(requests.length,1,'second rapid user op stays serialized');
 saveItem.resolve({ok:true,preset:{id:3,name:'Night Patch'},paramRevision:12,libraryRevision:6});
 assert.equal((await rapidSave).ok,true);
 const applyItem=await waitUser('user preset apply');
 assert.equal(applyItem.request.action,'userPresetApply');
 assert.equal(applyItem.request.id,0);
 assert.equal(applyItem.request.presetId,2);
 assert.equal(applyItem.request.expectedRevision,12,'rapid apply uses the save-updated drone revision');
 assert.equal(applyItem.request.expectedLibraryRevision,6,'rapid apply uses the save-updated library revision');
 assert.equal(applyItem.request.generation,9);
 applyItem.resolve({ok:true,preset:{id:2,name:'Bright'},paramRevision:13,libraryRevision:6});
 assert.equal((await rapidApply).ok,true);
 assert.deepEqual(requests.map(request=>request.action),['userPresetSave','userPresetApply'],'rapid save/apply dispatch in order');
 assert.equal(api.currentParamRevision(0),13);assert.equal(api.currentUserPresetRevision(),6);
 const staleUser=api.applyDroneUserSynthPreset(0,1);
 const staleUserItem=await waitUser('stale user apply');
 assert.equal(staleUserItem.request.expectedRevision,13);
 assert.equal(staleUserItem.request.expectedLibraryRevision,6);
 staleUserItem.resolve({ok:false,error:'Drone parameters changed; refresh state before retrying'});
 const staleUserReply=await staleUser;
 assert.equal(staleUserReply.ok,false);
 assert(errors.at(-1).includes('Drone parameters changed'),'stale user preset rejection surfaces status feedback');
 assert.equal(api.currentParamRevision(0),13);
 const malformedUser=api.saveDroneSynthPreset(0,'Bad Reply');
 const malformedUserItem=await waitUser('malformed user reply');
 malformedUserItem.resolve({ok:true,preset:{id:4,name:'Bad Reply'},paramRevision:14});
 const malformedUserReply=await malformedUser;
 assert.equal(malformedUserReply.ok,false);assert(malformedUserReply.error.includes('revision unavailable'));
 assert.equal(api.currentParamRevision(0),13);assert.equal(api.currentUserPresetRevision(),6);
 const changedUser=api.applyDroneUserSynthPreset(0,1);
 snapshot={...snapshot,generation:10};
 const changedUserReply=await changedUser;
 assert.equal(changedUserReply.ok,false);assert(changedUserReply.error.includes('Drone session changed'));
 assert.deepEqual(requests.map(request=>request.action),['userPresetSave','userPresetApply','userPresetApply','userPresetSave'],'generation change before dispatch sends no user preset command');
 assert(errors.at(-1).includes('Drone session changed'));
 const beforeInvalidUser=requests.length;
 const invalidUser=await api.applyDroneUserSynthPreset(0,0);
 assert.equal(invalidUser.ok,false);assert(errors.at(-1).includes('Unknown user drone preset'));
 assert.equal(requests.length,beforeInvalidUser,'invalid user preset ID sends no command');
 // Prompt wrappers reuse the same workers without new visible controls.
 snapshot={generation:11,audioReady:true,drones:[{id:0,name:'Night',synthPreset:'My Lead',params:{cutoff:333}}],
  droneParamRevisions:[20],droneUserPresetRevision:7,
  droneUserPresets:[{id:1,name:'My Lead'},{id:2,name:'Bright'}]};
 api.paramRevisions.clear();
 context.window.prompt=()=>null;
 const cancelledSave=await api.promptSaveDroneSynthPreset(0);
 assert.equal(cancelledSave.cancelled,true);
 let promptMessage='',promptDefault='';
 context.window.prompt=(message,value)=>{promptMessage=message;promptDefault=value;return null;};
 const cancelledLoad=await api.promptLoadDroneSynthPreset(0);
 assert.equal(cancelledLoad.cancelled,true);
 assert(promptMessage.includes('Load Drone Preset')&&promptMessage.includes('1: My Lead')&&promptMessage.includes('2: Bright'),'load prompt lists saved IDs and names');
 assert.equal(promptDefault,'My Lead','load prompt defaults to the remembered saved preset');
 requests.length=0;errors.length=0;
 context.window.prompt=()=> '  ';
 const blankName=await api.promptSaveDroneSynthPreset(0);
 assert.equal(blankName.ok,false);assert(errors.at(-1).includes('Enter a drone preset name'));
 assert.equal(requests.length,0,'blank prompt name sends no save command');
 context.window.prompt=()=> 'Bright';
 const loadByName=api.promptLoadDroneSynthPreset(0);
 const promptApplyItem=await waitUser('prompt load apply');
 assert.equal(promptApplyItem.request.action,'userPresetApply');
 assert.equal(promptApplyItem.request.presetId,2);
 assert.equal(promptApplyItem.request.expectedRevision,20);
 assert.equal(promptApplyItem.request.expectedLibraryRevision,7);
 assert.equal(promptApplyItem.request.generation,11);
 promptApplyItem.resolve({ok:true,preset:{id:2,name:'Bright'},paramRevision:21,libraryRevision:7});
 assert.equal((await loadByName).ok,true);
 assert.equal(api.currentParamRevision(0),21);
 const beforeUnknownPrompt=requests.length;
 context.window.prompt=()=> 'Missing';
 const missingPrompt=await api.promptLoadDroneSynthPreset(0);
 assert.equal(missingPrompt.ok,false);assert(errors.at(-1).includes('Unknown user drone preset'));
 assert.equal(requests.length,beforeUnknownPrompt,'unknown load prompt name sends no apply command');
 snapshot={...snapshot,droneUserPresets:[]};
 context.window.prompt=()=> 'Any';
 const emptyPrompt=await api.promptLoadDroneSynthPreset(0);
 assert.equal(emptyPrompt.ok,false);assert(errors.at(-1).includes('No saved user drone presets'));
 assert.equal(requests.length,beforeUnknownPrompt,'empty user preset library sends no apply command');
 snapshot={...snapshot,droneUserPresets:[{id:1,name:'My Lead'}]};
 context.window.prompt=()=> ' New Patch ';
 const saveByName=api.promptSaveDroneSynthPreset(0);
 const promptSaveItem=await waitUser('prompt save');
 assert.equal(promptSaveItem.request.action,'userPresetSave');
 assert.equal(promptSaveItem.request.name,' New Patch ');
 assert.equal(promptSaveItem.request.expectedRevision,21);
 assert.equal(promptSaveItem.request.expectedLibraryRevision,7);
 promptSaveItem.resolve({ok:true,preset:{id:5,name:' New Patch '},paramRevision:22,libraryRevision:8});
 assert.equal((await saveByName).ok,true);
 assert.equal(api.currentParamRevision(0),22);assert.equal(api.currentUserPresetRevision(),8);
 // Rename user preset shares the same serialized worker and library revision.
 requests.length=0;errors.length=0;
 let pendingRename=[];
 rpcHandler=request=>new Promise((resolve,reject)=>pendingRename.push({request,resolve,reject}));
 const waitRename=async label=>{
  for(let n=0;n<20&&!pendingRename.length;++n)await Promise.resolve();
  assert(pendingRename.length,'pending '+label);
  return pendingRename.shift();
 };
 const renameWork=api.renameDroneUserSynthPreset(1,'My Lead Renamed');
 const renameItem=await waitRename('user preset rename');
 assert.equal(renameItem.request.operation,'drone');assert.equal(renameItem.request.action,'userPresetRename');
 assert.equal(renameItem.request.presetId,1);assert.equal(renameItem.request.name,'My Lead Renamed');
 assert.equal(renameItem.request.expectedLibraryRevision,8);
 assert.equal(renameItem.request.generation,11);
 assert(Number.isInteger(renameItem.request.expiresAt)&&renameItem.request.expiresAt>Date.now()-50&&renameItem.request.expiresAt<=Date.now()+3000);
 renameItem.resolve({ok:true,preset:{id:1,name:'My Lead Renamed'},libraryRevision:9});
 assert.equal((await renameWork).ok,true);
 assert.equal(api.currentUserPresetRevision(),9);
 // Confirming the current user preset name is accepted as a no-op with the
 // unchanged library revision and without touching the drone sound revision.
 const sameNameWork=api.renameDroneUserSynthPreset(1,'My Lead Renamed');
 const sameNameItem=await waitRename('same-name user preset rename');
 assert.equal(sameNameItem.request.operation,'drone');assert.equal(sameNameItem.request.action,'userPresetRename');
 assert.equal(sameNameItem.request.presetId,1);assert.equal(sameNameItem.request.name,'My Lead Renamed');
 assert.equal(sameNameItem.request.expectedLibraryRevision,9);
 sameNameItem.resolve({ok:true,preset:{id:1,name:'My Lead Renamed'},libraryRevision:9});
 const sameNameReply=await sameNameWork;
 assert.equal(sameNameReply.ok,true);
 assert.equal(api.currentUserPresetRevision(),9,'same-name rename keeps the unchanged library revision');
 assert.equal(api.currentParamRevision(0),22,'same-name rename leaves the drone sound revision unchanged');
 const staleRename=api.renameDroneUserSynthPreset(1,'Stale Rename');
 const staleRenameItem=await waitRename('stale user preset rename');
 staleRenameItem.resolve({ok:false,error:'User presets changed; refresh state before retrying'});
 const staleRenameReply=await staleRename;
 assert.equal(staleRenameReply.ok,false);
 assert(errors.at(-1).includes('User presets changed'),'stale user rename surfaces status feedback');
 const malformedRename=api.renameDroneUserSynthPreset(1,'Bad Reply');
 const malformedRenameItem=await waitRename('malformed user rename');
 malformedRenameItem.resolve({ok:true,preset:{id:1,name:'Bad Reply'}});
 const malformedRenameReply=await malformedRename;
 assert.equal(malformedRenameReply.ok,false);
 assert(malformedRenameReply.error.includes('revision unavailable'));
 const invalidRename=await api.renameDroneUserSynthPreset(0,'No Id');
 assert.equal(invalidRename.ok,false);assert(errors.at(-1).includes('Unknown user drone preset'));
 snapshot={generation:12,audioReady:true,
  drones:[{id:0,name:'Night',synthPreset:'My Lead Renamed',params:{}}],
  droneParamRevisions:[22],droneUserPresetRevision:10,
  droneUserPresets:[{id:1,name:'My Lead Renamed',model:0},{id:2,name:'Bright',model:0}]};
 api.paramRevisions.clear();
 let renamePrompt='',renameDefault='';
 context.window.prompt=(message,value)=>{renamePrompt=message;renameDefault=value;return 'Renamed Final';};
 requests.length=0;errors.length=0;
 const promptRename=api.promptRenameDroneSynthPreset(0);
 const promptRenameItem=await waitRename('prompt rename');
 assert(renamePrompt.includes('Rename Drone Preset')&&renameDefault==='My Lead Renamed');
 assert.equal(promptRenameItem.request.action,'userPresetRename');
 assert.equal(promptRenameItem.request.presetId,1);assert.equal(promptRenameItem.request.name,'Renamed Final');
 assert.equal(promptRenameItem.request.expectedLibraryRevision,10);assert.equal(promptRenameItem.request.generation,12);
 promptRenameItem.resolve({ok:true,preset:{id:1,name:'Renamed Final'},libraryRevision:11});
 assert.equal((await promptRename).ok,true);
 assert.equal(api.currentUserPresetRevision(),11);
 context.window.prompt=()=> '   ';
 const beforeBlankRename=requests.length;
 const blankRename=await api.promptRenameDroneSynthPreset(0);
 assert.equal(blankRename.ok,false);assert(errors.at(-1).includes('Enter a drone preset name'));
 assert.equal(requests.length,beforeBlankRename,'blank rename sends no request');
 context.window.prompt=()=>null;
 const cancelledRename=await api.promptRenameDroneSynthPreset(0);
 assert.equal(cancelledRename.cancelled,true);
 console.log('PASS: drone card SAVE/LOAD/RENAME user synth preset library uses shared ordered revision-fenced save/apply/rename requests, prompt name/list feedback and fail-closed status');

 // Legacy factory-name collisions: both the factory preset and the loaded user
 // preset remain in grouped main/LIVE catalogs with distinct option values,
 // deterministic remembered-label selection, and exact native request routing.
 {
  const collisionSnapshot={generation:14,audioReady:true,
   drones:[{id:0,name:'Night',synthPreset:'Sub Kick',params:{model:0}}],
   droneParamRevisions:[30],droneUserPresetRevision:4,
   dronePresets:[
    {name:'Cold Bass',group:'Bass/Lead',model:0,params:{model:'analog'},available:true},
    {name:'Sub Kick',group:'Kick',model:1,params:{model:'kick'},available:true},
    {name:'Noise Snare',group:'Snare',model:2,params:{model:'snare'},available:true}],
   droneUserPresets:[
    {id:7,name:'Sub Kick',model:0},
    {id:12,name:'Noise Snare',model:0},
    {id:13,name:'My Lead',model:0}]};
  snapshot=collisionSnapshot;
  const allCollision=api.droneSynthPresetCatalog(snapshot);
  assert.deepEqual(plainValue(allCollision.map(entry=>[entry.kind,entry.name,entry.value,entry.group,entry.model])),
   [['factory','Cold Bass','Cold Bass','Bass/Lead',0],
    ['factory','Sub Kick','Sub Kick','Kick',1],
    ['factory','Noise Snare','Noise Snare','Snare',2],
    ['user','Sub Kick','user:7','User/Other',0],
    ['user','Noise Snare','user:12','User/Other',0],
    ['user','My Lead','My Lead','User/Other',0]],
   'LIVE full catalog exposes colliding factory and user presets with distinct option values');
  const analogCollision=api.droneSynthPresetCatalog(snapshot,{model:0});
  assert.deepEqual(plainValue(analogCollision.map(entry=>[entry.kind,entry.name,entry.value])),
   [['factory','Cold Bass','Cold Bass'],['user','Sub Kick','user:7'],['user','Noise Snare','user:12'],['user','My Lead','My Lead']],
   'main Analog model catalog keeps colliding legacy user presets');
  const kickCollision=api.droneSynthPresetCatalog(snapshot,{model:1});
  assert.deepEqual(plainValue(kickCollision.map(entry=>[entry.kind,entry.name,entry.value])),
   [['factory','Sub Kick','Sub Kick']],
   'main Kick model catalog keeps the factory preset without dropping or duplicating the Analog user entry');
  const collisionSelect=makeOption('select');
  api.syncDroneSynthPresetOptions(collisionSelect,analogCollision,'Sub Kick',undefined,0);
  assert.equal(collisionSelect.value,'user:7','main Analog select resolves the remembered legacy name to the colliding user option');
  const liveCollisionSelect=makeOption('select');
  api.syncDroneSynthPresetOptions(liveCollisionSelect,allCollision,'Sub Kick',undefined,0);
  assert.equal(liveCollisionSelect.value,'user:7','LIVE select resolves the colliding label by current Analog model');
  api.syncDroneSynthPresetOptions(liveCollisionSelect,allCollision,'Sub Kick',undefined,1);
  assert.equal(liveCollisionSelect.value,'Sub Kick','LIVE select resolves the colliding label to factory for Kick model');
  api.syncDroneSynthPresetOptions(liveCollisionSelect,allCollision,'Noise Snare',undefined,0);
  assert.equal(liveCollisionSelect.value,'user:12','LIVE select resolves the Snare collision to the legacy user preset by model');
  const liveCollisionOptions=flattenPresetOptions(liveCollisionSelect);
  assert(liveCollisionOptions.find(option=>option.value==='Sub Kick'&&option.dataset.presetKind==='factory'&&option.textContent==='Sub Kick'),
   'factory option remains exposed with its plain value');
  assert(liveCollisionOptions.find(option=>option.value==='user:7'&&option.dataset.presetKind==='user'&&option.textContent==='Sub Kick'&&!option.disabled),
   'colliding legacy user option remains exposed and selectable');
  assert(liveCollisionOptions.find(option=>option.value==='user:12'&&option.dataset.presetKind==='user'&&option.textContent==='Noise Snare'&&!option.disabled),
   'colliding legacy Snare user option remains exposed and selectable');
  // Post-rename collision state: the factory-labelled model-2 drone keeps
  // selecting factory Noise Snare while the renamed Analog user preset selects
  // its own user entry in both main and LIVE PRST catalogs.
  const renamedSnapshot={generation:15,audioReady:true,
   drones:[
    {id:0,name:'Night',synthPreset:'Noise Snare',params:{model:2}},
    {id:1,name:'Other',synthPreset:'Legacy Snare Renamed',params:{model:0}}],
   droneParamRevisions:[31,22],droneUserPresetRevision:5,
   dronePresets:collisionSnapshot.dronePresets,
   droneUserPresets:[
    {id:7,name:'Sub Kick',model:0},
    {id:12,name:'Legacy Snare Renamed',model:0},
    {id:13,name:'My Lead',model:0}]};
  const renamedMainSnare=makeOption('select');
  api.syncDroneSynthPresetOptions(renamedMainSnare,
   api.droneSynthPresetCatalog(renamedSnapshot,{model:2}),'Noise Snare',undefined,2);
  assert.equal(renamedMainSnare.value,'Noise Snare','main model-2 select keeps factory Noise Snare after user rename');
  const renamedMainSnareOptions=flattenPresetOptions(renamedMainSnare);
  assert(renamedMainSnareOptions.some(option=>option.value==='Noise Snare'&&option.dataset.presetKind==='factory'&&option.textContent==='Noise Snare'&&!option.disabled),
   'main model-2 catalog exposes the factory Noise Snare entry after user rename');
  assert(!renamedMainSnareOptions.some(option=>option.dataset.presetKind==='user'),
   'main model-2 catalog omits Analog user presets after rename');
  const renamedLive=makeOption('select');
  const renamedLiveAll=api.droneSynthPresetCatalog(renamedSnapshot);
  api.syncDroneSynthPresetOptions(renamedLive,renamedLiveAll,'Noise Snare',undefined,2);
  assert.equal(renamedLive.value,'Noise Snare','LIVE model-2 select keeps factory Noise Snare after user rename');
  api.syncDroneSynthPresetOptions(renamedLive,renamedLiveAll,'Legacy Snare Renamed',undefined,0);
  assert.equal(renamedLive.value,'Legacy Snare Renamed','LIVE Analog select resolves the renamed user preset');
  const renamedLiveOptions=flattenPresetOptions(renamedLive);
  assert(renamedLiveOptions.some(option=>option.value==='Legacy Snare Renamed'&&option.dataset.presetKind==='user'&&option.textContent==='Legacy Snare Renamed'&&!option.disabled),
   'LIVE catalog exposes the renamed user preset as a selectable user option');
  const renamedMainAnalog=makeOption('select');
  api.syncDroneSynthPresetOptions(renamedMainAnalog,
   api.droneSynthPresetCatalog(renamedSnapshot,{model:0}),'Legacy Snare Renamed',undefined,0);
  assert.equal(renamedMainAnalog.value,'Legacy Snare Renamed','main Analog select resolves the renamed user preset');
  const collisionUserCatalog=api.droneUserPresetCatalog(snapshot);
  assert.deepEqual(plainValue(collisionUserCatalog.map(entry=>[entry.id,entry.name])),
   [[7,'Sub Kick'],[12,'Noise Snare'],[13,'My Lead']],
   'prompt user catalog keeps colliding legacy names by stable ID');
  requests.length=0;errors.length=0;
  let collisionPending=[];
  rpcHandler=request=>new Promise((resolve,reject)=>collisionPending.push({request,resolve,reject}));
  const waitCollision=async label=>{
   for(let n=0;n<20&&!collisionPending.length;++n)await Promise.resolve();
   assert(collisionPending.length,'pending '+label);
   return collisionPending.shift();
  };
  const collisionUserApply=api.applyDroneSynthPreset(0,'user:7');
  const collisionUserItem=await waitCollision('collision user preset apply');
  assert.equal(collisionUserItem.request.action,'userPresetApply');
  assert.equal(collisionUserItem.request.presetId,7);
  assert.equal(collisionUserItem.request.expectedRevision,30);
  assert.equal(collisionUserItem.request.expectedLibraryRevision,4);
  collisionUserItem.resolve({ok:true,preset:{id:7,name:'Sub Kick'},paramRevision:31,libraryRevision:4});
  assert.equal((await collisionUserApply).ok,true);
  const collisionFactoryApply=api.applyDroneSynthPreset(0,'Sub Kick');
  const collisionFactoryItem=await waitCollision('collision factory preset apply');
  assert.equal(collisionFactoryItem.request.action,'synthPreset');
  assert.equal(collisionFactoryItem.request.preset,'Sub Kick');
  assert.equal(collisionFactoryItem.request.expectedRevision,31);
  collisionFactoryItem.resolve({ok:true,preset:'Sub Kick',paramRevision:32});
  assert.equal((await collisionFactoryApply).ok,true);
  assert.deepEqual(requests.map(request=>request.action),['userPresetApply','synthPreset'],
   'colliding options route exactly to user ID apply and factory name recall');
  console.log('PASS: colliding legacy user presets and same-named factory presets stay in grouped main/LIVE PRST catalogs with distinct deterministic routing');
 }

 // Delayed-queue regression: a slow preset RPC keeps model/preset edits
 // serialized but must not block immediate play/stop, volume, mute, solo, copy
 // or FX commands; solo expiry is stamped at dispatch.
 {
  snapshot={generation:15,audioReady:true,
   drones:[
    {id:0,name:'Night',synthPreset:'',muted:false,signalChain:'Q',chain:chain(),params:{model:0,volume:0.4}},
    {id:1,name:'Other',synthPreset:'',muted:false,signalChain:'Q',chain:chain(),params:{model:0,volume:0.4}}],
   droneParamRevisions:[40,40],droneUserPresetRevision:0,
   dronePresets:[
    {name:'Cold Bass',group:'Bass/Lead',model:0,params:{model:'analog'},available:true},
    {name:'Broken Circuit',group:'FX/Other',model:0,params:{model:'analog'},available:true}]};
  requests.length=0;errors.length=0;
  let delayedPending=[];
  rpcHandler=request=>new Promise((resolve,reject)=>delayedPending.push({request,resolve,reject}));
  const waitDelayed=async predicate=>{
   for(let n=0;n<40;++n){
    const index=delayedPending.findIndex(item=>predicate(item.request));
    if(index>=0)return delayedPending.splice(index,1)[0];
    await Promise.resolve();
   }
   assert.fail('missing delayed request '+JSON.stringify(delayedPending.map(item=>item.request)));
  };
  const firstPreset=api.applyDroneSynthPreset(0,'Cold Bass');
  const firstPresetItem=await waitDelayed(request=>request.action==='synthPreset');
  assert.equal(firstPresetItem.request.preset,'Cold Bass');
  assert.equal(firstPresetItem.request.expectedRevision,40);
  const queuedPreset=api.applyDroneSynthPreset(0,'Broken Circuit');
  const queuedModel=api.setDroneModel(0,3);
  assert.equal(delayedPending.length,0,'rapid preset/model edits remain serialized behind the in-flight preset');
  const immediatePlay=api.togglePlay(0);
  const immediateVolume=api.setVolume(0,0.75);
  const immediateMute=api.toggleMute(0);
  const soloStarted=Date.now();
  const immediateSolo=api.toggleSolo(0);
  const immediateCopy=api.send({action:'copy',id:1,target:0});
  const fxEdit=api.droneFxRequest(0,api.droneFxByLetter.get('Q'),'enable',{enabled:true});
  const immediatePlayItem=await waitDelayed(request=>request.action==='toggle');
  const immediateVolumeItem=await waitDelayed(request=>request.action==='param'&&request.key==='volume');
  const immediateMuteItem=await waitDelayed(request=>request.action==='mute');
  const immediateSoloItem=await waitDelayed(request=>request.action==='solo');
  const immediateCopyItem=await waitDelayed(request=>request.action==='copy');
  const fxReadItem=await waitDelayed(request=>request.action==='chainGet');
  assert.equal(immediatePlayItem.request.id,0);
  assert.equal(immediateVolumeItem.request.value,0.75);
  assert.equal(immediateMuteItem.request.value,true);
  assert.equal(immediateCopyItem.request.id,1);assert.equal(immediateCopyItem.request.target,0);
  assert.equal(immediateSoloItem.request.id,0);
  assert.equal(immediateSoloItem.request.generation,15);
  assert(Number.isInteger(immediateSoloItem.request.expiresAt)
   &&immediateSoloItem.request.expiresAt>=soloStarted+3000-50
   &&immediateSoloItem.request.expiresAt<=Date.now()+3000,
   'queued solo expiry is stamped at dispatch, not before a slow preset wait');
  assert.equal(delayedPending.filter(item=>item.request.action==='synthPreset').length,0,
   'second preset choice stays queued until the first resolves');
  // FX read/edit proceeds through its own track queue while the preset RPC is pending.
  fxReadItem.resolve({ok:true,chain:{...chain(),order:'Q'},chainRevision:12});
  const fxEditItem=await waitDelayed(request=>request.action==='chainSet');
  assert.equal(fxEditItem.request.effect,'equalizer');
  assert.equal(fxEditItem.request.enabled,true);
  fxEditItem.resolve({ok:true,chain:{...chain(),order:'Q',equalizer:{enabled:true,preset:0,values:Array(24).fill(0)}},chainRevision:13});
  assert.equal((await fxEdit).ok,true,'FX command completes while the preset RPC remains pending');
  immediatePlayItem.resolve({ok:true});
  immediateVolumeItem.resolve({ok:true});
  immediateMuteItem.resolve({ok:true});
  immediateSoloItem.resolve({ok:true});
  immediateCopyItem.resolve({ok:true});
  assert.equal((await immediatePlay).ok,true);
  assert.equal((await immediateVolume).ok,true);
  assert.equal((await immediateMute).ok,true);
  assert.equal((await immediateSolo).ok,true);
  assert.equal((await immediateCopy).ok,true);
  // Now resolve the first preset; the serialized second preset runs with the
  // updated revision, then the queued model edit runs and advances it.
  firstPresetItem.resolve({ok:true,preset:'Cold Bass',paramRevision:41});
  assert.equal((await firstPreset).ok,true);
  const secondPresetItem=await waitDelayed(request=>request.action==='synthPreset');
  assert.equal(secondPresetItem.request.preset,'Broken Circuit');
  assert.equal(secondPresetItem.request.expectedRevision,41,'rapid queued preset uses the first accepted revision');
  assert.equal(delayedPending.filter(item=>item.request.key==='model').length,0,'model edit still waits behind the queued preset');
  secondPresetItem.resolve({ok:true,preset:'Broken Circuit',paramRevision:42});
  assert.equal((await queuedPreset).ok,true);
  const modelItem=await waitDelayed(request=>request.action==='param'&&request.key==='model');
  assert.equal(modelItem.request.value,3);
  modelItem.resolve({ok:true,paramRevision:43});
  assert.equal((await queuedModel).ok,true);
  assert.equal(api.currentParamRevision(0),43);
  assert.deepEqual(requests.map(request=>request.action),
   ['synthPreset','toggle','param','mute','solo','copy','chainGet','chainSet','synthPreset','param'],
   'immediate commands overtake the pending preset while preset/model edits stay in order');
  console.log('PASS: delayed drone preset RPC does not block play/volume/mute/solo/copy/FX, stamps solo expiry at dispatch and preserves rapid preset/model ordering');
 }

 // Existing drone card WAV control: shared native export request, bounded
 // filename/expiry, unavailable/busy guards and fail-closed rejection feedback.
 snapshot={generation:12,audioReady:true,exportBusy:false,exportStatus:'',
  drones:[{id:0,name:'Night / Lead',params:{}},{id:4,name:'',params:{}}]};
 requests.length=0;errors.length=0;
 assert.equal(api.droneExportFilename(snapshot.drones[0],123456),'Night___Lead_Drone_1_123456.wav');
 assert.equal(api.droneExportFilename(snapshot.drones[1],77),'Drone_5_77.wav');
 assert.deepEqual(JSON.parse(JSON.stringify(api.droneExportRequest(0,snapshot.drones[0],12,123456))),
  {operation:'drone',action:'export',id:0,generation:12,filename:'Night___Lead_Drone_1_123456.wav',expiresAt:127456});
 let dispatchedExport=null;
 rpcHandler=async request=>{dispatchedExport=request;return {ok:true};};
 const exportStartedAt=Date.now();
 const exportReply=await api.requestDroneExport(0);
 assert.equal(exportReply.ok,true);
 assert.equal(requests.length,1);
 assert.equal(requests[0].operation,'drone');assert.equal(requests[0].action,'export');
 assert.equal(requests[0].id,0);assert.equal(requests[0].generation,12);
 assert(requests[0].filename.endsWith('.wav')&&requests[0].filename.includes('Night___Lead_Drone_1_'));
 assert(Number.isInteger(requests[0].expiresAt)&&requests[0].expiresAt>=exportStartedAt+4000-50&&requests[0].expiresAt<=Date.now()+4000);
 assert.equal(JSON.stringify(dispatchedExport),JSON.stringify(requests[0]),'drone export uses the exact shared native request');
 snapshot={...snapshot,exportBusy:true,exportStatus:'Saving WAV'};
 const busyExport=await api.requestDroneExport(0);
 assert.equal(busyExport.ok,false);assert.equal(busyExport.error,'Saving WAV');assert.equal(requests.length,1);
 assert(errors.at(-1).includes('Saving WAV'));
 snapshot={...snapshot,exportBusy:false,audioReady:false};
 const notReadyExport=await api.requestDroneExport(0);
 assert.equal(notReadyExport.ok,false);assert(notReadyExport.error.includes('Audio is not ready'));
 assert.equal(requests.length,1);assert(errors.at(-1).includes('Audio is not ready'));
 snapshot={...snapshot,audioReady:true};
 rpcHandler=async request=>({ok:false,error:'Command expired; refresh state before retrying'});
 const rejectedExport=await api.requestDroneExport(0);
 assert.equal(rejectedExport.ok,false);assert.equal(rejectedExport.error,'Command expired; refresh state before retrying');
 assert.equal(requests.length,2);assert(errors.at(-1).includes('Command expired'));
 console.log('PASS: drone card enables only the existing WAV control and dispatches the shared native dry/wet export request with bounded expiry, busy/audio guards and fail-closed feedback');
}).catch(error=>{console.error(error);process.exitCode=1;});
