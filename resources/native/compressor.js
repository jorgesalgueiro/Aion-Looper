// SPDX-License-Identifier: AGPL-3.0-only
// Original C presentation, shared selected-loop tab and native command owner.
// No AudioContext, compressor DSP, PCM traffic or browser-side settings owner.
(()=>{
 const names=['threshold','ratio','knee','attack','release','gain','mix'];
 const fields=[['Thr',-100,0,1],['Rat',1,20,.1],['Knee',0,40,1],['Att',0,1,.001],['Rel',.01,1,.01],['Gain',0,20,.1],['Mix',0,1,.01]];
 const defaults=[-16,4,10,.01,.15,2,1];
 const presets=['default','modern','drums','guitar','vocals','soft','hard','sustain','parallel-crush','gentle-glide','snap'];
 (window.AionEffectUiSchemas ||= {}).compressor={names,presets,defaults};
 window.AionCompressorPanel=({target,rpc,current,notify})=>{
  const doc=target.document||document;
  const id=name=>target.id?target.id(name):name;
  const mount=target.mount||doc.getElementById('fx-controls-container');
  let alive=true,curveBusy=false,curveKey='',points=null,changed=true,drawAt=0,lastOwner=null,presetSerial=0,presetRejected=null;
  const controls=[],windowListeners=[];
  const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
  const module=doc.createElement('div');module.className='retro-module';module.style.borderColor='lightgreen';
  module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'compressor';
  if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
  module.innerHTML=`<div class="module-header" style="color:lightgreen"><span id="${id('native-compressor-title')}">COMPRESSOR (C)</span><label><input type="checkbox" id="${id('native-compressor-enabled')}"> Comp</label></div><div class="module-content"><div class="preset-row effect-preset-row"><label>Preset:</label><select class="effect-preset-select" id="${id('sel_compressor')}" aria-label="Compressor Preset"><option value="">-- Select Preset --</option></select></div><div style="text-align:center"><canvas id="${id('compCurveCanvas')}" width="320" height="120" style="background:#111;border:1px solid #444;margin-bottom:5px" aria-label="Compressor input-output display curve"></canvas></div><div id="${id('native-compressor-controls')}"></div></div>`;
  mount.append(module);
  const byId=name=>module.querySelector('#'+id(name));
  const preset=byId('sel_compressor'),enabled=byId('native-compressor-enabled'),canvas=byId('compCurveCanvas'),ctx=canvas.getContext('2d'),titleEl=byId('native-compressor-title');
  const send=(action,data={},coalesce)=>{if(target.onEdit)target.onEdit();return target.dispatch(action,data,coalesce);};
  for(const title of presets)preset.add(new Option(title,title));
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
  preset.addEventListener('change',()=>{presetChange();});
  enabled.addEventListener('change',()=>{if(target.toggle)target.toggle(enabled);else send('toggle');});
  for(const [p,name]of names.entries()){
   const [label,min,max,step]=fields[p],row=document.createElement('div');row.className='slider-container';row.style.cssText='display:flex;align-items:center;gap:4px;margin-bottom:20px';
   const text=document.createElement('label'),input=document.createElement('input'),value=document.createElement('span');
   input.id=id('compressor'+name[0].toUpperCase()+name.slice(1));text.htmlFor=input.id;text.textContent=label;text.style.cssText='font-size:10px;width:32px';
   input.type='range';input.min=min;input.max=max;input.step=step;input.value=defaults[p];input.style.cssText='flex:1;min-width:20px;margin:8px 4px';
   value.id=input.id+'Val';value.style.cssText='font-size:10px;width:44px;text-align:right';
   const edit=new window.AionMidiSliderEdit(input);
   input.addEventListener('input',()=>{value.textContent=input.value;send('set',{values:{[name]:Number(input.value)}},`compressor:${name}`);});
   input.addEventListener('dblclick',()=>{input.value=defaults[p];send('set',{values:{[name]:defaults[p]}},`compressor:${name}`);});
   controls.push({name,input,value,edit});row.append(text,input,value);module.querySelector('#'+id('native-compressor-controls')).append(row);
  }
  module.addEventListener('keydown',e=>e.stopPropagation());
  function draw(){
   ctx.clearRect(0,0,320,120);ctx.fillStyle='#666';ctx.font='8px monospace';ctx.fillText('OUT',2,8);ctx.fillText('IN',308,118);
   ctx.strokeStyle='#333';ctx.lineWidth=1;ctx.beginPath();
   for(let db=-60;db<=0;db+=12){const x=320+(db/60)*320,y=-(db/60)*120;ctx.moveTo(x,0);ctx.lineTo(x,120);ctx.moveTo(0,y);ctx.lineTo(320,y);}ctx.stroke();
   if(points){ctx.strokeStyle='#0f0';ctx.lineWidth=2;ctx.beginPath();ctx.moveTo(0,120);points.forEach((db,i)=>ctx.lineTo(i,120-((db+60)/60)*120));ctx.stroke();}
  }
  const reveal=()=>{module.style.scrollMarginTop=`${Math.ceil(doc.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16}px`;module.scrollIntoView({block:'start',behavior:'instant'});};
  onWindow('blur',()=>{for(const c of controls)c.input.blur();});
  onWindow('pagehide',()=>{alive=false;points=null;});
  function update(){
   const s=current(),settings=target.state(s);if(!alive||!s||!settings)return;
   const owner=target.identity(s),ownerChanged=owner!==lastOwner;
   if(ownerChanged){lastOwner=owner;points=null;changed=true;curveKey='';presetRejected=null;}
   const forcePreset=presetRejected===owner,ready=target.ready(s),disabled=target.kind==='input'&&!ready;
   titleEl.textContent=target.label(s);
   enabled.checked=!!settings.enabled;enabled.disabled=disabled;
   preset.disabled=disabled;
   if(target.syncField?target.syncField(preset,ownerChanged,forcePreset):true)preset.value=settings.preset??'';
   for(const c of controls){
    const number=Number(settings.values?.[c.name]??c.input.value);
    if(target.kind==='input'){
     if(ownerChanged)c.input.value=number;
     c.edit.update(number,false);
     c.value.textContent=Number(c.input.value).toFixed(c.name==='attack'?3:2);
     c.input.disabled=disabled;
    }else{
     c.edit.update(number,true);c.value.textContent=number.toFixed(c.name==='attack'?3:2);
    }
   }
   const next=JSON.stringify([owner,settings]);
   if(target.curve&&!curveBusy&&next!==curveKey&&Date.now()-drawAt>=100){
    curveBusy=true;drawAt=Date.now();const requestOwner=owner,requestSettings=JSON.stringify(settings);
    target.curve(s).then(reply=>{
     if(!alive||target.identity(current())!==requestOwner||JSON.stringify(target.state(current()))!==requestSettings)return;
     if(!reply?.ok)throw Error(reply?.error||'Compressor curve unavailable');points=reply.points;curveKey=next;changed=true;
    }).catch(e=>{if(alive)notify(e.message);}).finally(()=>{curveBusy=false;});
   }
   if(changed){draw();changed=false;}
  }
  const destroy=()=>{
   alive=false;points=null;
   for(const [type,handler]of windowListeners)if(typeof window.removeEventListener==='function')window.removeEventListener(type,handler);
   windowListeners.length=0;
   for(const c of controls)c.edit.destroy?.();
  };
  return {module,update,reveal,destroy};
 };
 window.AionCompressorUI=({rpc,enqueue,current,notify,equalizer})=>{
  let alive=true;const toggles=[];
  const target={
   kind:'loop',key:'compressor',document:document,id:name=>name,mount:document.getElementById('fx-controls-container'),capabilities:{presets:true},
   label:()=>`Loop ${equalizer.selectedTrack()+1} — COMPRESSOR (C)`,
   identity:s=>`${s?.generation??0}:${equalizer.selectedTrack()}`,
   state:s=>s?.tracks?.[equalizer.selectedTrack()]?.compressor,
   ready:s=>!!s?.audioReady,
   dispatch:(action,data={},coalesce)=>enqueue(equalizer.selectedTrack(),{action,...data},coalesce),
   curve:()=>rpc({operation:'compressor',action:'curve',track:equalizer.selectedTrack()}),
   midiBound:()=>true,syncField:()=>true
  };
  const panel=window.AionCompressorPanel({target,rpc,current,notify});
  window.addEventListener('pagehide',()=>{alive=false;});
  return {
   bindRow(row,id){
    const input=row.querySelector(`input[id$="-${id}-compressor"]`);if(!input)return;
    input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle Comp';
    input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});equalizer.select(id);});
    const label=input.nextElementSibling;if(label){label.title='Compressor controls';label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(id);panel.reveal();});}
    toggles.push({input,track:id});
   },
   update(){
    panel.update();
    const s=current();if(!alive||!s)return;
    for(const t of toggles){t.input.checked=!!s.tracks[t.track]?.compressor?.enabled;t.input.disabled=!s.audioReady;}
   }
  };
 };
})();
