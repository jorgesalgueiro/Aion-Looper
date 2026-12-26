// SPDX-License-Identifier: AGPL-3.0-only
// Focused presentation/command adapter coverage for the sampler regular FX
// chain. Exercises the production looper.js block with native-shaped snapshots
// and verifies shared target mapping, serialized exact-target edits, preset
// catalog honesty and generated sampler markup.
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
 const catalog=[
  {key:'eq',letter:'Q',name:'EQ',panel:'AionEqualizerPanel',toggle:'eQ',color:'#4fd'},
  {key:'compressor',letter:'C',name:'Compressor',panel:'AionCompressorPanel',toggle:'Comp',color:'lightgreen'},
  {key:'delay',letter:'D',name:'Delay',panel:'AionDelayPanel',toggle:'Dlay',color:'green'},
  {key:'drive',letter:'T',name:'Distortion',panel:'AionDrivePanel',toggle:'disTr',color:'yellow'},
  {key:'fuzz',letter:'F',name:'Fuzz',panel:'AionDrivePanel',toggle:'Fuzz',color:'orange'},
  {key:'reverb',letter:'B',name:'Reverb',panel:'AionReverbPanel',toggle:'revB',color:'lightblue'},
  {key:'dusk',letter:'K',name:'Dusk',panel:'AionDuskPanel',toggle:'dusK',color:'SlateBlue'},
  {key:'zigZ',letter:'Z',name:'ZigZ',panel:'AionZigZPanel',toggle:'zigZ',color:'#ff00ff'},
  {key:'griz',letter:'G',name:'Griz',panel:'AionGrizPanel',toggle:'Griz',color:'gray'}];
 const eqValues=Array(24).fill(0), delayValues=[.375,4,3000,.4,0,.8,0];
 const makeChain=()=>({order:'QCDB',
  reverse:false,
  equalizer:{enabled:true,preset:1,values:[...eqValues]},
  compressor:{enabled:false,preset:0,values:[-16,4,10,.01,.15,2,1]},
  delay:{enabled:true,preset:0,values:[...delayValues],repeatMode:'feedback',repeatCount:1},
  drives:[{enabled:false,preset:0,values:[40,.5,4000,.8,1]},{enabled:true,preset:0,values:[8,0,6000,.9,1]},{enabled:false,preset:0,values:[45,0,3000,.5,1]}],
  reverb:{enabled:true,preset:5,engine:'convolution',values:[1,.15,1.2,1.8,20000,0]},
  dusk:{enabled:false,preset:0,values:[1500,.2,.5,0,0,.4,0,.8]},
  zigZ:{enabled:false,preset:0,values:[4,.7,0]},
  griz:{enabled:false,preset:0,values:[4,1,.8,.5,10,0,1,0,1]}});
 let revision=7, chain=makeChain();
 const requests=[],errors=[],panels=[];
 const mount=make(),fxContainer=make();
 const context={window:{AionEffectCatalog:catalog,AionEffectUiSchemas:{
   eq:{names:Array.from({length:24},(_,i)=>'eq'+i),presets:['Drums']},
   compressor:{names:['threshold','ratio','knee','attack','release','gain','mix'],presets:['default']},
   delay:{names:['time','repetitions','damp','mix','panSpeed','panDepth','sync'],presets:['default']},
   distortion:{names:['amount','shape','tone','volume','mix'],indices:[0,1,2,3,4],presets:['default']},
   overdrive:{names:['drive','tone','volume','mix'],indices:[0,2,3,4],presets:['Clean Boost']},
   fuzz:{names:['gain','bias','tone','volume','mix'],indices:[0,2,3,4],presets:['Big Muff']},
   dusk:{names:['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'],presets:['default']},
   zigZ:{names:['rate','depth','phase'],presets:['default']},
   griz:{names:['rate','wave','depth','bias','drive','vcfMode','makeup','slewLimit','mix'],presets:['default']}}},
  document:{createElement:()=>make(),getElementById:id=>id==='fx-controls-container'?fxContainer:null,activeElement:null},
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
   if(request.operation!=='sampler')return {ok:true,schema:1,controls:[],presets:[]};
   if(request.action==='chainGet')return {ok:true,chain:structuredClone(chain),chainRevision:revision};
   if(request.action==='chainSet'||request.action==='fullPreset'||request.action==='chainPreset'||request.action==='chainPresetById'){
    if(request.expectedRevision!==revision)return {ok:false,error:'changed'};
    if(request.effect==='drive'&&Number.isInteger(request.index)){
     const target=chain.drives[request.index];
     if(request.values)target.values=request.values;
     if(request.enabled!==undefined)target.enabled=request.enabled;
     if(request.reset)target.enabled=false;
    } else if(request.effect){
     const target=chain[request.effect];
     if(!target)return {ok:false,error:'unknown effect'};
     if(request.values)target.values=request.values;
     if(request.enabled!==undefined)target.enabled=request.enabled;
     if(request.preset!==undefined)target.preset=request.preset;
     if(request.width){target.values[3+3*(request.width.band-1)+2]=2.5;target.preset=0;}
     if(request.reset){target.enabled=false;target.preset=0;}
    }
    if(request.order!==undefined)chain.order=request.order;
    return {ok:true,chain:structuredClone(chain),chainRevision:++revision};
   }
   return {ok:false,error:'unsupported'};
  }};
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
 const names='samplerFxRequest,samplerFxTarget,samplerEffectRequest,samplerFxByLetter,samplerChainView,cacheSamplerFxReply,samplerChainPresetCatalog,syncSamplerChainPresetSelect,syncSamplerFullPresetSelect,rebuildSamplerFxCatalog,renderSamplerFx,renderSamplerFxLinks';
 vm.runInContext(text.slice(begin,end)+`\nthis.fx={${names}};`,context);
 const fx=context.fx;
 fx.rebuildSamplerFxCatalog();
 assert.deepEqual([...fx.samplerFxByLetter.keys()].sort(),['B','C','D','F','G','K','O','Q','T','Z']);
 const meta=fx.samplerFxByLetter.get('O');
 assert.equal(meta.panelKey,'drive');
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
 const reverbTarget=fx.samplerFxTarget(0,fx.samplerFxByLetter.get('B'),mount);
 assert.equal(reverbTarget.capabilities.machineEngine,false);
 assert.equal(reverbTarget.state(context.snapshot).preset,'hall');
 const reverbReply=await reverbTarget.dispatch('preset',{preset:'small',engine:'convolution'});
 assert.equal(reverbReply.ok,true);
 assert.equal(requests.at(-1).preset,'small');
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
 // Rejected edits keep the cached accepted state coherent and report errors.
 revision+=1;
 const stale=await eqTarget.dispatch('set',{values:{lsGain:3}});
 assert.equal(stale.ok,false);assert(errors.length>0);
 context.snapshot.samplers.forEach(sampler=>{sampler.chain=structuredClone(chain);sampler.chainRevision=revision;});
 const presetCatalog=fx.samplerChainPresetCatalog();
 assert.equal(presetCatalog.find(entry=>entry.value==='factory:Master Glue').disabled,false);
 assert.equal(presetCatalog.find(entry=>entry.value==='factory:Full With Arp').disabled,true);
 assert.equal(presetCatalog.find(entry=>entry.value==='user:4').disabled,false);
 const chainPresetReply=await fx.samplerFxRequest(0,()=>({action:'chainPreset',preset:'Master Glue'}));
 assert.equal(chainPresetReply.ok,true);assert.equal(requests.at(-1).action,'chainPreset');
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
 context.snapshot.samplers[0].chain.reverse=true;
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.deepEqual(linkContainer.children.map(holder=>holder.children[0].dataset.samplerFx),['reverse','Q','C','D','B']);
 assert.equal(linkContainer.children[0].children[0].checked,true);
 assert.equal(linkContainer.children[1].children[0].checked,true);
 assert.equal(linkContainer.children[2].children[0].checked,false);
 linkContainer.children[1].children[1].listeners.click({stopPropagation(){}});
 assert.equal(context.equalizer.selected,'sampler-0');
 assert.equal(panels[0].module.revealed,true);
 // Renaming the sampler updates the existing named panels' return navigation.
 context.snapshot.samplers[0].name='DJ Lead';
 fx.renderSamplerFx(0);
 assert.equal(panels[3].module.header.returnLabel,'Return to DJ Lead');
 context.snapshot.samplers[0].signalChain='QAVC';
 fx.renderSamplerFxLinks(0,linkRoot,context.snapshot.samplers[0]);
 assert.deepEqual(linkContainer.children.map(holder=>holder.children[0].dataset.samplerFx),['reverse','Q','A','V','C']);
 assert.equal(linkContainer.children[2].dataset.unavailable,'true');
 assert.equal(linkContainer.children[2].children[0].disabled,true);
 assert.equal(linkContainer.children[3].dataset.unavailable,'true');
 assert.equal(linkContainer.children[2].children[1].disabled,true);
 console.log('PASS: sampler FX shared target mapping, overdrive stored index, reverb/eq/curve dispatch, serialized revisions, honest preset catalog, named scope and colored link/checkbox ordering');
 const markupSource=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8');
 const markupCtx={window:{}};vm.createContext(markupCtx);
 vm.runInContext(markupSource,markupCtx);
 const markup=markupCtx.window.AionSamplerMarkup([{id:0,name:'Lead',volume:.8,pan:5,speed:1,looping:true,hasClip:true,clipFrames:8,clipSampleRate:8000,signalChain:'QCDB',chain:{reverse:true}}]);
 for(const token of ['data-sampler-fx-toolbar="0"','data-sampler-fx-open="0"','data-sampler-full-preset="0"','data-sampler-chain-preset="0"','data-sampler-chain="0"','data-sampler-mixin-link="0"','data-sampler-fx-links="0"','data-sampler-reverse="0"'])assert(markup.includes(token),'sampler markup retains '+token);
 assert.equal(markup.includes('data-sampler-chain="0" maxlength="256" value="QCDB"'),true);
 console.log('PASS: sampler card markup keeps reference controls and adds shared FX toolbar hooks');
})().then(()=>process.exit(0)).catch(error=>{console.error(error);process.exit(1);});
