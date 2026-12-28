// SPDX-License-Identifier: AGPL-3.0-only
// Original B panel/controls, sharing the native reverb command and receipt owner.
(()=>{
 // Original B control order, ranges, steps and initial values.
 const fields=[
  ['volume','Vol',.1,3,.01,1],['mix','Mix',0,1,.01,.15],['duration','Dur',.1,5,.1,1.2],
  ['decay','Decay',.1,5,.1,1.8],['damp','Damp',500,20000,100,20000],['predelay','PreDly',0,.25,.005,0]
 ];
 // Native catalogue order/identity. Rooms are selected by these presets, as in
 // the preserved panel; the command layer keeps the explicit room action.
 const presets=Object.freeze(['small','studio','medium','large','hall','plate','bright-plate','spring','cathedral','washed-out','tight-drum','ambient-cloud','dark-cave','dub-space','vocal-room','garage','shimmer-hall']);
 window.AionReverbPresetNames=presets;
 const machinePresets=['smooth-plate','bright-plate','big-plate','vocal-plate','drum-plate','dark-plate','shimmer-plate'];
 // Machine mode remaps the six sliders to plate order (decay/damping/low cut/
 // pre-delay/mix/unmask) while keeping stable DOM ids for the panel.
 const machineFields=[['decay','Decay',.1,10,.1,2.5],['damping','Damping',500,20000,100,12000],['lowCut','Low Cut',20,500,5,80],['predelay','PreDly',0,.1,.005,.02],['mix','Mix',0,1,.01,.35],['unmask','Unmask',0,1,.01,.5]];
 // Conservative MIDI surface: live controls only (targets 153..156).
 const midiTarget={volume:153,mix:154,damp:155,predelay:156,duration:157,decay:158};
 window.AionReverbPanel=({target,current})=>{
  const doc=target.document||document;
  const id=name=>target.id?target.id(name):name;
  const mount=target.mount||doc.getElementById('fx-controls-container');
  let alive=true,engineShown='',lastOwner=null,presetSerial=0,presetRejected=null;
  const controls=[],windowListeners=[];
  const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
  const module=doc.createElement('div');module.id=id('native-reverb-panel');module.className='retro-module';module.style.borderColor='lightblue';
  module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'reverb';
  if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
  const header=doc.createElement('div');header.className='module-header';header.style.color='lightblue';
  const title=doc.createElement('span');title.id=id('native-reverb-title');title.textContent='CONV. REVERB (B)';
  const enableLabel=doc.createElement('label');
  const enabled=doc.createElement('input');enabled.type='checkbox';enabled.id=id('native-reverb-enabled');
  enableLabel.append(enabled,doc.createTextNode(' revB'));header.append(title,enableLabel);
  const content=doc.createElement('div');content.className='module-content';
  const presetRow=doc.createElement('div');presetRow.className='preset-row effect-preset-row';
  const presetLabel=doc.createElement('label');presetLabel.textContent='Preset:';
  const preset=doc.createElement('select');preset.className='effect-preset-select';preset.id=id('sel_reverb');preset.setAttribute('aria-label','Reverb Preset');
  const blank=doc.createElement('option');blank.value='';blank.textContent='-- Select --';preset.append(blank);
  for(const name of presets){const option=doc.createElement('option');option.value=name;option.textContent=name;preset.append(option);}
  const engine=doc.createElement('select');engine.className='effect-preset-select';engine.id=id('sel_reverb_engine');engine.setAttribute('aria-label','Reverb Engine');
  for(const [value,label] of [['convolution','Convolution'],['machine','Machine Plate']]){const option=doc.createElement('option');option.value=value;option.textContent=label;engine.append(option);}
  const reset=doc.createElement('button');reset.type='button';reset.id=id('native-reverb-reset');reset.textContent='Reset';
  presetRow.append(presetLabel,engine,preset,reset);
  const rows=doc.createElement('div');rows.id=id('native-reverb-controls');
  content.append(presetRow,rows);module.append(header,content);
  mount.append(module);
  const send=(action,data={},key)=>{if(target.onEdit)target.onEdit();return target.dispatch(action,data,key);};
  const presetChange=async()=>{
   if(!preset.value)return;
   const owner=target.identity(current()),s=++presetSerial;presetRejected=null;
   const pending=send('preset',{preset:preset.value,engine:engineShown});
   if(pending&&typeof pending.then==='function'){
    const reply=await pending;
    if(alive&&!reply?.ok&&s===presetSerial&&owner===target.identity(current())&&target.kind==='input'){
     presetRejected=owner;update();
    }
   }
  };
  preset.addEventListener('change',()=>{presetChange();});
  engine.addEventListener('change',()=>{if(target.capabilities?.machineEngine===false)return;send('engine',{engine:engine.value});});
  enabled.addEventListener('change',()=>{if(target.toggle)target.toggle(enabled);else send('toggle');});
  reset.addEventListener('click',()=>send('reset'));
  preset.disabled=enabled.disabled=reset.disabled=true;
  for(const [name,label,min,max,step,initial] of fields){
   const row=doc.createElement('div');row.className='slider-container';row.style.cssText='display:flex;align-items:center;gap:4px;margin-bottom:20px';
   const text=doc.createElement('label'),input=doc.createElement('input'),value=doc.createElement('span');
   input.id=id('reverb'+name[0].toUpperCase()+name.slice(1));text.htmlFor=input.id;text.textContent=label;text.style.cssText='font-size:10px;width:54px';
   input.type='range';input.min=min;input.max=max;input.step=step;input.setAttribute('aria-label',label);input.style.cssText='flex:1;min-width:20px;margin:8px 4px';
   value.id=input.id+'Val';value.style.cssText='font-size:10px;width:60px;text-align:right';
   input.disabled=true;
   const edit=new window.AionMidiSliderEdit(input);
   const control={name,initial,text,input,value,edit};
   input.addEventListener('input',()=>{value.textContent=Number(input.value).toFixed(2);send('set',{parameter:control.name,value:Number(input.value)},'reverb:'+control.name);});
   input.addEventListener('dblclick',()=>{input.value=control.initial;value.textContent=control.initial.toFixed(2);send('set',{parameter:control.name,value:control.initial},'reverb:'+control.name);});
   controls.push(control);row.append(text,input,value);rows.append(row);
  }
  module.addEventListener('keydown',e=>e.stopPropagation());onWindow('pagehide',()=>{alive=false;});
  const reveal=()=>{module.style.scrollMarginTop=`${Math.ceil(doc.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16}px`;module.scrollIntoView({block:'start',behavior:'instant'});};
  function update(){
   const s=current(),settings=target.state(s);if(!alive||!s||!settings)return;
   const owner=target.identity(s),ownerChanged=owner!==lastOwner;
   if(ownerChanged){lastOwner=owner;presetRejected=null;}
   const supportsMachine=target.capabilities?.machineEngine!==false;
   const ready=target.ready(s),machine=supportsMachine&&settings.engine==='machine';
   if(target.kind==='loop')window.AionReverbMachineEngine=machine;
   const family=machine?'machine':'convolution';
   if(engineShown!==family){
    engineShown=family;
    const names=machine?machinePresets:presets,defs=machine?machineFields:fields;
    while(preset.firstChild)preset.removeChild(preset.firstChild);
    const blank=doc.createElement('option');blank.value='';blank.textContent='-- Select --';preset.append(blank);
    for(const n of names){const o=doc.createElement('option');o.value=n;o.textContent=n;preset.append(o);}
    for(let i=0;i<controls.length;++i){const c=controls[i],d=defs[i];c.name=d[0];c.initial=d[5];c.text.textContent=d[1];
     c.input.min=d[2];c.input.max=d[3];c.input.step=d[4];c.input.setAttribute('aria-label',d[1]);}
   }
   const forcePreset=presetRejected===owner;
   title.textContent=target.label(s,machine);
   engine.value=family;engine.disabled=!ready||!supportsMachine;
   enabled.checked=!!settings.enabled;
   if(target.syncField?target.syncField(preset,ownerChanged,forcePreset):true)preset.value=machine?(settings.platePreset??''):(settings.preset??'');
   preset.disabled=enabled.disabled=reset.disabled=!ready;
   const values=machine?settings.plate:settings.values;
   for(const c of controls){
    const number=Number(values?.[c.name]??c.initial);const targetId=machine?153+controls.indexOf(c):midiTarget[c.name];
    if(target.kind==='input'){
     if(ownerChanged)c.input.value=number;
     c.edit.update(number,false);
     c.value.textContent=Number(c.input.value).toFixed(2);
     c.input.disabled=!ready;
    }else{
     const bound=target.midiBound?target.midiBound(c.name,s,{machine,index:controls.indexOf(c),targetId}):(targetId!==undefined?!!s.midi?.bindings[targetId]:true);
     c.edit.update(number,bound);c.value.textContent=number.toFixed(2);c.input.disabled=!ready;
    }
   }
  }
  const destroy=()=>{
   alive=false;
   for(const [type,handler]of windowListeners)if(typeof window.removeEventListener==='function')window.removeEventListener(type,handler);
   windowListeners.length=0;
   for(const c of controls)c.edit.destroy?.();
  };
  return {module,update,reveal,destroy};
 };
 window.AionReverbUI=({current,equalizer,enqueue})=>{
  let alive=true;const toggles=[];
  const target={
   kind:'loop',key:'reverb',document:document,id:name=>name,mount:document.getElementById('fx-controls-container'),capabilities:{presets:true,machineEngine:true},
   label:(_s,machine)=>`Loop ${equalizer.selectedTrack()+1} — ${machine?'MACHINE PLATE (V)':'CONV. REVERB (B)'}`,
   identity:s=>`${s?.generation??0}:${equalizer.selectedTrack()}`,
   state:s=>s?.tracks?.[equalizer.selectedTrack()]?.reverb,
   ready:s=>!!s?.audioReady,
   dispatch:(action,data={},key)=>enqueue(equalizer.selectedTrack(),{action,...data},key),
   midiBound:(name,s,info)=>{const t=info?.targetId;return t!==undefined?!!s.midi?.bindings[t]:true;},
   syncField:()=>true
  };
  const panel=window.AionReverbPanel({target,current});
  window.addEventListener('pagehide',()=>{alive=false;});
  return {
   bindRow(row,id){const input=row.querySelector(`input[id$="-${id}-reverb"]`);if(!input)return;
    input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle Reverb';
    input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});equalizer.select(id);});
    const label=input.nextElementSibling;if(label)label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(id);panel.reveal();});
    toggles.push({input,track:id});
   },
   update(){panel.update();const s=current();if(!alive||!s)return;
    const ready=!!s.audioReady;
    for(const t of toggles){const other=s.tracks?.[t.track]?.reverb;t.input.checked=!!other?.enabled;t.input.disabled=!ready;}
   }
  };
 };
})();
