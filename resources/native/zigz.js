// SPDX-License-Identifier: AGPL-3.0-only
// Original Z zigZ PAN controls; presentation only, shared native owner.
(()=>{
 const fields=[['rate','Rate (Beats)',.05,32,.05,4],['depth','Depth',0,1,.01,.7],['phase','Phase',0,1,.01,0]];
 const presets=['default','slow-pan','fast-chop','offset-mid','subtle-sway','tremolo-pulse','wide-drift'];
 (window.AionEffectUiSchemas ||= {}).zigZ={names:fields.map(field=>field[0]),presets};
 // Regular zigZ panel reused by loop tracks and input FX placements. The
 // target adapter owns the command/state path; this file only presents it.
 window.AionZigZPanel=({target,current})=>{
  const doc=target.document||document;
  const id=name=>target.id?target.id(name):name;
  const mount=target.mount||doc.getElementById('fx-controls-container');
  let alive=true,lastOwner=null,presetSerial=0,presetRejected=null;
  const controls=[],windowListeners=[];
  const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
  const module=doc.createElement('div');module.id=id('native-zigz-panel');module.className='retro-module';module.style.borderColor='#ff00ff';
  module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'zigZ';
  if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
  const header=doc.createElement('div');header.className='module-header';header.style.color='#ff00ff';
  const title=doc.createElement('span');title.id=id('native-zigz-title');title.textContent='zigZ PAN (Z)';
  const label=doc.createElement('label'),enabled=doc.createElement('input');enabled.type='checkbox';enabled.id=id('native-zigz-enabled');label.append(enabled,doc.createTextNode(' zigZ'));header.append(title,label);
  const content=doc.createElement('div');content.className='module-content';
  const presetRow=doc.createElement('div');presetRow.className='preset-row effect-preset-row';
  const preset=doc.createElement('select');preset.className='effect-preset-select';preset.id=id('sel_zigz');preset.setAttribute('aria-label','zigZ Preset');
  for(const name of ['',...presets]){const option=doc.createElement('option');option.value=name;option.textContent=name||'-- Select --';preset.append(option);}
  const reset=doc.createElement('button');reset.type='button';reset.id=id('native-zigz-reset');reset.textContent='Reset';presetRow.append(preset,reset);
  const rows=doc.createElement('div');rows.id=id('native-zigz-controls');content.append(presetRow,rows);module.append(header,content);mount.append(module);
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
   const label=doc.createElement('label'),input=doc.createElement('input'),value=doc.createElement('span');input.id=id('zigZ'+name[0].toUpperCase()+name.slice(1));label.htmlFor=input.id;label.textContent=text;label.style.cssText='font-size:10px;width:64px';
   input.type='range';input.min=min;input.max=max;input.step=step;input.value=initial;input.disabled=true;input.setAttribute('aria-label',text);input.style.cssText='flex:1;min-width:20px;margin:8px 4px';value.id=input.id+'Val';value.style.cssText='font-size:10px;width:60px;text-align:right';
   const edit=new window.AionMidiSliderEdit(input);input.addEventListener('input',()=>{value.textContent=input.value;send('set',{parameter:name,value:Number(input.value)},'zigz:'+name);});
   input.addEventListener('dblclick',()=>send('set',{parameter:name,value:initial},'zigz:'+name));controls.push({name,input,value,edit});row.append(label,input,value);rows.append(row);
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
     c.value.textContent=String(Number(c.input.value));
     c.input.disabled=disabled;
    }else{
     c.edit.update(n,target.midiBound?target.midiBound(c.name,p,s):false);c.value.textContent=String(n);c.input.disabled=!ready||failed;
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
 window.AionZigZUI=({current,equalizer,enqueue})=>{
  let alive=true;const toggles=[];
  const target={
   kind:'loop',key:'zigZ',document:document,id:name=>name,mount:document.getElementById('fx-controls-container'),capabilities:{presets:true},
   label:(s,info)=>`Loop ${equalizer.selectedTrack()+1} — zigZ PAN (Z)${info?.failed?' — restore failed: Reset to recover':''}`,
   identity:s=>`${s?.generation??0}:${equalizer.selectedTrack()}`,
   state:s=>s?.tracks?.[equalizer.selectedTrack()]?.zigZ,
   effectState:s=>{const t=s?.tracks?.[equalizer.selectedTrack()];return {busy:!!t?.zigZBusy,failed:!!t?.zigZFailed};},
   ready:s=>!!s?.audioReady,
   dispatch:(action,data={},key)=>enqueue(equalizer.selectedTrack(),{action,...data},key),
   midiBound:(name,p,s)=>!!s?.midi?.bindings[167+p],
   syncField:()=>true
  };
  const panel=window.AionZigZPanel({target,current});
  window.addEventListener('pagehide',()=>{alive=false;});
  return {
   bindRow(row,id){const input=row.querySelector('input[id$="-'+id+'-zigZ"]');if(!input)return;input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle zigZ';input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});equalizer.select(id);});const label=input.nextElementSibling;if(label)label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(id);panel.reveal();});toggles.push({input,track:id});},
   update(){panel.update();const s=current();if(!alive||!s)return;
    for(const toggle of toggles){toggle.input.checked=!!s.tracks?.[toggle.track]?.zigZ?.enabled;toggle.input.disabled=!s.audioReady||!!s.tracks?.[toggle.track]?.zigZFailed;}
   }
  };
 };
})();
