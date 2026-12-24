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
 for(const name of ['equalizer','compressor','delay'])vm.runInContext(fs.readFileSync(path.join(root,`resources/native/${name}.js`),'utf8'),context);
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
 assert(requests.filter(r=>r.action==='chainSet').every(r=>r.id===0&&Number.isSafeInteger(r.expectedRevision)));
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
 console.log('PASS: production drone FX order/membership, colored regular links, named scope, return navigation, serialized exact-target edits, stored-index mapping, delay repeats and external-owner rejection');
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
  const tabs=[0,1,2,3].map(index=>({click(){clicks.push(index);}}));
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
  console.log('PASS: shared return navigation switches exact workspace, offsets sticky header, reveals source, stays idempotent and tracks renamed labels');
 }
}).catch(error=>{console.error(error);process.exitCode=1;});
