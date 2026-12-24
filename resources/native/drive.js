// SPDX-License-Identifier: AGPL-3.0-only
// T/O/F presentation only. One native settings/DSP owner serves GUI/CLI/MIDI.
(()=>{
 const variants=[['distortion','T','yellow'],['overdrive','O','red'],['fuzz','F','orange']];
 const variantInfo=Object.fromEntries(variants.map(([name,code,color])=>[name,{name,code,color}]));
 window.AionDrivePanel=({target,rpc,current,notify})=>{
  const doc=target.document||document;
  const id=name=>target.id?target.id(name):name;
  const mount=target.mount||doc.getElementById('fx-controls-container');
  const {name,code,color}=target.variant;
  let alive=true,lastOwner=null,presetSerial=0,presetRejected=null;
  const panel={name,code,color,module:null,enabled:null,preset:null,controls:[],ready:false};
  const windowListeners=[];
  const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
  const module=doc.createElement('div');module.className='retro-module';module.style.borderColor=color;
  module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'drive';module.dataset.driveKind=name;
  if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
  const header=doc.createElement('div');header.className='module-header';header.style.color=color;
  const titleEl=doc.createElement('span');titleEl.id=id(`native-${name}-title`);titleEl.textContent=`${name.toUpperCase()} (${code})`;
  const enableLabel=doc.createElement('label'),enabled=doc.createElement('input');enabled.id=id(`native-${name}-enabled`);enabled.type='checkbox';enabled.disabled=true;
  enableLabel.append(enabled,doc.createTextNode(' '+name));header.append(titleEl,enableLabel);
  const content=doc.createElement('div');content.className='module-content';
  const presetRow=doc.createElement('div');presetRow.className='preset-row effect-preset-row';
  const presetLabel=doc.createElement('label');presetLabel.textContent='Preset:';
  const preset=doc.createElement('select');preset.className='effect-preset-select';preset.id=id(`sel_${name}`);preset.setAttribute('aria-label',`${name} Preset`);preset.disabled=true;
  const blank=doc.createElement('option');blank.value='';blank.textContent='-- Select Preset --';preset.append(blank);
  presetRow.append(presetLabel,preset);
  const rows=doc.createElement('div');rows.id=id(`native-${name}-controls`);
  content.append(presetRow,rows);module.append(header,content);mount.append(module);panel.module=module;panel.enabled=enabled;panel.preset=preset;
  const send=(action,data={},key)=>{if(target.onEdit)target.onEdit();return target.dispatch(action,data,key);};
  const presetChange=async()=>{
   if(!preset.value)return;
   const owner=target.identity(current()),s=++presetSerial;presetRejected=null;
   const pending=send('preset',{preset:preset.value});
   if(pending&&typeof pending.then==='function'){
    const reply=await pending;
    if(alive&&!reply?.ok&&s===presetSerial&&owner===target.identity(current())&&target.kind==='input'){
     presetRejected=owner;update();
    }
   }
  };
  enabled.addEventListener('change',()=>{if(target.toggle)target.toggle(enabled);else send('toggle');});preset.addEventListener('change',()=>{presetChange();});
  module.addEventListener('keydown',e=>e.stopPropagation());
  rpc({operation:'drive',track:0,effect:name,action:'get'}).then(reply=>{
   if(!alive)return;if(!reply.ok||reply.schema!==1||!Array.isArray(reply.controls)||reply.controls.length>5||!Array.isArray(reply.presets)||reply.presets.length>17)throw Error(reply.error||'Invalid drive control schema');
   (window.AionEffectUiSchemas ||= {})[name]={names:reply.controls.map(c=>c.name),indices:reply.controls.map((c,position)=>Number.isInteger(c.index)&&c.index>=0&&c.index<5?c.index:position),presets:reply.presets,defaults:reply.controls.map(c=>c.initial)};
   for(const title of reply.presets)preset.add(new Option(title,title));
   for(const control of reply.controls){
    const p=control.name;if(typeof p!=='string'||!['initial','min','max','step'].every(k=>Number.isFinite(control[k])))throw Error('Invalid drive control');
    const row=doc.createElement('div');row.className='slider-container';row.style.cssText='display:flex;align-items:center;gap:4px;margin-bottom:20px';
    const label=doc.createElement('label'),input=doc.createElement('input'),value=doc.createElement('span');
    input.id=id(name+p[0].toUpperCase()+p.slice(1));input.type='range';input.min=control.min;input.max=control.max;input.step=control.step;input.value=control.initial;input.style.cssText='flex:1;min-width:20px;margin:8px 4px';
    label.htmlFor=input.id;label.textContent=p==='volume'?'Vol':p[0].toUpperCase()+p.slice(1);label.style.cssText='font-size:10px;width:44px';value.id=input.id+'Val';value.style.cssText='font-size:10px;width:54px;text-align:right';
    const edit=new window.AionMidiSliderEdit(input);
    input.addEventListener('input',()=>{value.textContent=input.value;send('set',{values:{[p]:Number(input.value)}},`${name}:${p}`);});
    input.addEventListener('dblclick',()=>send('set',{values:{[p]:control.initial}},`${name}:${p}`));
    row.append(label,input,value);rows.append(row);panel.controls.push({name:p,input,value,edit});
   }panel.ready=true;update();
  }).catch(e=>{if(alive)notify(e.message);});
  onWindow('blur',()=>{for(const c of panel.controls)c.input.blur();});
  onWindow('pagehide',()=>alive=false);
  const reveal=()=>{module.style.scrollMarginTop=`${Math.ceil(doc.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16}px`;module.scrollIntoView({block:'start',behavior:'instant'});};
  function update(){
   const s=current(),settings=target.state(s);if(!alive||!s||!settings)return;
   const owner=target.identity(s),ownerChanged=owner!==lastOwner;
   if(ownerChanged){lastOwner=owner;presetRejected=null;}
   const forcePreset=presetRejected===owner,ready=target.ready(s),available=panel.ready&&ready;
   titleEl.textContent=target.label(s);
   enabled.disabled=!available;preset.disabled=!available;
   enabled.checked=!!settings.enabled;
   if(target.syncField?target.syncField(preset,ownerChanged,forcePreset):true)preset.value=settings.preset??'';
   for(const c of panel.controls){
    const number=Number(settings.values?.[c.name]??c.input.value);
    if(target.kind==='input'){
     if(ownerChanged)c.input.value=number;
     c.edit.update(number,false);
     c.value.textContent=String(Number(c.input.value));
     c.input.disabled=!available;
    }else{
     c.input.disabled=!available;c.edit.update(number,true);c.value.textContent=String(number);
    }
   }
  }
  const destroy=()=>{
   alive=false;
   for(const [type,handler]of windowListeners)if(typeof window.removeEventListener==='function')window.removeEventListener(type,handler);
   windowListeners.length=0;
   for(const c of panel.controls)c.edit.destroy?.();
  };
  return {name,code,color,module,update,reveal,destroy,ready:()=>panel.ready,controls:()=>panel.controls,target};
 };
 window.AionDriveUI=({rpc,current,enqueue,notify,equalizer})=>{
  let alive=true;const panels=[];
  const container=document.getElementById('fx-controls-container');
  for(const [name,code,color]of variants){
   const target={
    kind:'loop',key:'drive',variant:variantInfo[name],document:document,id:key=>key,mount:container,capabilities:{presets:true},
    label:()=>`Loop ${equalizer.selectedTrack()+1} — ${name.toUpperCase()} (${code})`,
    identity:s=>`${s?.generation??0}:${equalizer.selectedTrack()}:${name}`,
    state:s=>s?.tracks?.[equalizer.selectedTrack()]?.drives?.[name],
    ready:s=>!!s?.audioReady,
    dispatch:(action,data={},key)=>enqueue(equalizer.selectedTrack(),{effect:name,action,...data},key),
    midiBound:()=>true,syncField:()=>true
   };
   const panel=window.AionDrivePanel({target,rpc,current,notify});panel.toggles=[];panels.push(panel);
  }
  window.addEventListener('pagehide',()=>{alive=false;});
  return {
   bindRow(row,track){for(const p of panels){const input=row.querySelector(`input[id$="-${track}-${p.name}"]`);if(!input)continue;
    input.dataset.nativeControl='true';input.title=`Toggle ${p.name}`;input.addEventListener('change',e=>{e.stopPropagation();enqueue(track,{effect:p.name,action:'toggle'});equalizer.select(track);});
    const label=input.nextElementSibling;if(label)label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(track);p.reveal();});
    p.toggles.push({input,track});
   }},
   update(){const s=current();if(!alive||!s)return;
    for(const p of panels){p.update();for(const t of p.toggles){t.input.disabled=!p.ready()||!s.audioReady;t.input.checked=!!s.tracks[t.track]?.drives?.[p.name]?.enabled;}}
   }
  };
 };
})();
