// SPDX-License-Identifier: AGPL-3.0-only
// Original G controls; presentation only, shared native owner.
(()=>{
 const fields=[['rate','Rate',.1,20,.1,4],['wave','Wave',0,3,1,1],['depth','Depth',0,1,.01,.8],['bias','Bias',0,1,.01,.5],['drive','Drive',1,50,.1,10],['vcfMode','Mode',0,2,1,0],['makeup','Makeup',0,4,.1,1],['slewLimit','Slew',0,1,.01,0],['mix','Mix',0,1,.01,1]];
 const presets=['default','slow-grind','fast-chop','bandpass-sweep','stutter','vinyl-crackle'];
 (window.AionEffectUiSchemas ||= {}).griz={names:fields.map(field=>field[0]),presets};
 window.AionGrizPanel=({target,current})=>{
  const doc=target.document||document;
  const id=name=>target.id?target.id(name):name;
  const mount=target.mount||doc.getElementById('fx-controls-container');
  let alive=true,lastOwner=null,presetSerial=0,presetRejected=null;
  const controls=[],windowListeners=[];
  const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
  const module=doc.createElement('div');module.id=id('native-griz-panel');module.className='retro-module';module.style.borderColor='gray';
  module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'griz';
  if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
  const header=doc.createElement('div');header.className='module-header';header.style.color='gray';
  const title=doc.createElement('span');title.id=id('native-griz-title');title.textContent='GRISTLEIZER (G)';
  const label=doc.createElement('label'),enabled=doc.createElement('input');enabled.type='checkbox';enabled.id=id('native-griz-enabled');label.append(enabled,doc.createTextNode(' griz'));header.append(title,label);
  const content=doc.createElement('div');content.className='module-content';
  const presetRow=doc.createElement('div');presetRow.className='preset-row effect-preset-row';
  const preset=doc.createElement('select');preset.className='effect-preset-select';preset.id=id('sel_griz');preset.setAttribute('aria-label','Griz Preset');
  for(const name of ['',...presets]){const option=doc.createElement('option');option.value=name;option.textContent=name||'-- Select --';preset.append(option);}
  const reset=doc.createElement('button');reset.type='button';reset.id=id('native-griz-reset');reset.textContent='Reset';presetRow.append(preset,reset);
  const rows=doc.createElement('div');rows.id=id('native-griz-controls');content.append(presetRow,rows);module.append(header,content);mount.append(module);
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
  preset.addEventListener('change',()=>{presetChange();});enabled.addEventListener('change',()=>{if(target.toggle)target.toggle(enabled);else send('toggle');});reset.addEventListener('click',()=>send('reset'));
  preset.disabled=enabled.disabled=reset.disabled=true;
  for(const [name,text,min,max,step,initial] of fields){
   const row=doc.createElement('div');row.className='slider-container';row.style.cssText='display:flex;align-items:center;gap:4px;margin-bottom:20px';
   const label=doc.createElement('label'),input=doc.createElement('input'),value=doc.createElement('span');input.id=id('griz'+name[0].toUpperCase()+name.slice(1));label.htmlFor=input.id;label.textContent=text;label.style.cssText='font-size:10px;width:54px';
   input.type='range';input.min=min;input.max=max;input.step=step;input.value=initial;input.disabled=true;input.setAttribute('aria-label',text);input.style.cssText='flex:1;min-width:20px;margin:8px 4px';value.id=input.id+'Val';value.style.cssText='font-size:10px;width:60px;text-align:right';
   const edit=new window.AionMidiSliderEdit(input);input.addEventListener('input',()=>{value.textContent=input.value;send('set',{parameter:name,value:Number(input.value)},'griz:'+name);});
   input.addEventListener('dblclick',()=>send('set',{parameter:name,value:initial},'griz:'+name));controls.push({name,input,value,edit});row.append(label,input,value);rows.append(row);
  }
  module.addEventListener('keydown',e=>e.stopPropagation());onWindow('pagehide',()=>{alive=false;});
  const reveal=()=>{module.style.scrollMarginTop=`${Math.ceil(doc.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16}px`;module.scrollIntoView({block:'start',behavior:'instant'});};
  function update(){
   const s=current(),settings=target.state(s);if(!alive||!s||!settings)return;
   const owner=target.identity(s),ownerChanged=owner!==lastOwner;
   if(ownerChanged){lastOwner=owner;presetRejected=null;}
   const t=target.effectState?target.effectState(s):null;
   const failed=!!t?.failed,busy=!!t?.busy;
   const ready=target.kind==='input'?target.ready(s):!!s.audioReady&&!busy;
   const forcePreset=presetRejected===owner,disabled=target.kind==='input'&&!ready;
   title.textContent=target.label(s,{failed});
   enabled.checked=!!settings.enabled;
   if(target.syncField){if(target.syncField(preset,ownerChanged,forcePreset))preset.value=settings.preset??'';}
   if(target.kind==='input'){
    enabled.disabled=disabled;preset.disabled=disabled;reset.disabled=disabled;
   }else{
    enabled.disabled=!ready||failed;preset.disabled=!ready||failed;reset.disabled=!ready;
   }
   for(const [p,c]of controls.entries()){
    const n=Number(settings.values?.[c.name]??c.input.value);
    if(target.kind==='input'){
     if(ownerChanged)c.input.value=n;
     c.edit.update(n,false);
     c.value.textContent=String(c.input.value);
     c.input.disabled=disabled;
    }else{
     c.edit.update(n,!!s.midi?.bindings[170+p]);c.value.textContent=String(n);c.input.disabled=!ready||failed;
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
 window.AionGrizUI=({current,equalizer,enqueue})=>{
  let alive=true;const toggles=[];
  const target={
   kind:'loop',key:'griz',document:document,id:name=>name,mount:document.getElementById('fx-controls-container'),capabilities:{presets:true},
   label:(s,info)=>`Loop ${equalizer.selectedTrack()+1} — GRISTLEIZER (G)${info?.failed?' — restore failed: Reset to recover':''}`,
   identity:s=>`${s?.generation??0}:${equalizer.selectedTrack()}`,
   state:s=>s?.tracks?.[equalizer.selectedTrack()]?.griz,
   effectState:s=>{const t=s?.tracks?.[equalizer.selectedTrack()];return {busy:!!t?.grizBusy,failed:!!t?.grizFailed};},
   ready:s=>!!s?.audioReady,
   dispatch:(action,data={},key)=>enqueue(equalizer.selectedTrack(),{action,...data},key),
   syncField:()=>true
  };
  const panel=window.AionGrizPanel({target,current});
  window.addEventListener('pagehide',()=>{alive=false;});
  return {
   bindRow(row,id){const input=row.querySelector('input[id$="-'+id+'-griz"]');if(!input)return;input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle Griz';input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});equalizer.select(id);});const label=input.nextElementSibling;if(label)label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(id);panel.reveal();});toggles.push({input,track:id});},
   update(){panel.update();const s=current();if(!alive||!s)return;
    for(const toggle of toggles){toggle.input.checked=!!s.tracks?.[toggle.track]?.griz?.enabled;toggle.input.disabled=!s.audioReady||!!s.tracks?.[toggle.track]?.grizFailed;}
   }
  };
 };
})();
