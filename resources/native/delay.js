// SPDX-License-Identifier: AGPL-3.0-only
// Original Delay panel/controls, sharing the native command and receipt owner.
(()=>{
 const fields=[['time','Time',.01,4,.01],['repetitions','Reps',0,10,1],['damp','Damp',200,20000,100],['mix','Mix',0,1,.01],['panSpeed','Pan Spd',0,5,.1],['panDepth','Pan Dpt',0,1,.1]];
 const presets=['default','slapback','dotted8th','dub','infinite','ping-pong','short-ambience','tape-echo','rhythmic'];
 (window.AionEffectUiSchemas ||= {}).delay={names:[...fields.map(field=>field[0]),'sync'],presets};
 // Focus alone never owns a selector. Protect only the newest queued/in-flight
 // local repeat gesture; native commands keep their existing bounded lifetime.
 window.AionDelayRepeatIntent=class {
  constructor({now=Date.now}={}){this.now=now;this.intent=null;}
  choose(track,snapshot,request,epoch=snapshot.tracks[track].clearEpoch){this.intent={track,request,generation:snapshot.generation,epoch,deadline:this.now()+3000,started:false};}
  start(request){if(this.intent?.request===request)this.intent.started=true;}
  settle(request){if(this.intent?.request===request)this.clear();}
  clear(){this.intent=null;}
  owns(track,snapshot,epoch=snapshot.tracks[track].clearEpoch){const p=this.intent;if(!p)return false;
   if(p.track!==track||p.generation!==snapshot.generation||p.epoch!==epoch||(!p.started&&this.now()>p.deadline)){this.clear();return false;}
   return true;
  }
 };
 window.AionDelayPanel=({target,current,notify})=>{
  const doc=target.document||document;
  const id=name=>target.id?target.id(name):name;
  const mount=target.mount||doc.getElementById('fx-controls-container');
  let alive=true,lastOwner=null,presetSerial=0,presetRejected=null;
  const controls=[],repeatIntent=new window.AionDelayRepeatIntent(),windowListeners=[];
  const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
  const module=doc.createElement('div');module.className='retro-module';module.style.borderColor='#fa0';
  module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'delay';
  if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
  module.innerHTML=`<div class="module-header" style="color:#fa0"><span id="${id('native-delay-title')}">DELAY (D)</span><label><input type="checkbox" id="${id('native-delay-enabled')}"> Dly</label></div><div class="module-content"><div class="preset-row effect-preset-row"><label>Preset:</label><select class="effect-preset-select" id="${id('sel_delay')}" aria-label="Delay Preset"><option value="">-- Select --</option></select></div><div style="margin:5px 0"><label><input type="checkbox" id="${id('delaySync')}"> Sync to Tempo</label></div><div class="preset-row effect-preset-row"><label for="${id('native-delay-mode')}">Repeats:</label><select id="${id('native-delay-mode')}" class="effect-preset-select"><option value="feedback">Feedback</option><option value="exact">Exact</option></select><select id="${id('native-delay-count')}" class="effect-preset-select" aria-label="Exact Delay Repeats"></select></div><div id="${id('native-delay-controls')}"></div></div>`;
  mount.append(module);
  const byId=name=>module.querySelector('#'+id(name));
  const preset=byId('sel_delay'),enabled=byId('native-delay-enabled'),sync=byId('delaySync'),mode=byId('native-delay-mode'),count=byId('native-delay-count'),titleEl=byId('native-delay-title'),repeatRow=mode.parentElement;
  const send=(action,data={},key)=>{if(target.onEdit)target.onEdit();return target.dispatch(action,data,key);};
  for(const p of presets)preset.add(new Option(p,p));for(let i=1;i<=10;++i)count.add(new Option(String(i),String(i)));
  const reset=doc.createElement('button');reset.type='button';reset.textContent='Reset';reset.id=id('native-delay-reset');reset.addEventListener('click',()=>send('reset'));preset.after(reset);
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
  preset.addEventListener('change',()=>{presetChange();});enabled.addEventListener('change',()=>{if(target.toggle)target.toggle(enabled);else send('toggle');});
  sync.addEventListener('change',()=>send('set',{parameter:'sync',value:sync.checked?1:0}));
  const repeats=()=>{
   const snapshot=current(),owner=target.repeatOwner?.(snapshot);if(!owner)return;
   const request={action:'repeats',repeatMode:mode.value,repeatCount:Number(count.value)};
   if(target.onEdit)target.onEdit();
   repeatIntent.choose(owner.track,snapshot,request,owner.epoch);
   target.dispatchCommand(request,'delay:repeats');
  };
  mode.addEventListener('change',repeats);count.addEventListener('change',repeats);
  for(const [name,label,min,max,step] of fields){const row=doc.createElement('div');row.className='slider-container';row.style.cssText='display:flex;align-items:center;gap:4px;margin-bottom:20px';
   const text=doc.createElement('label'),input=doc.createElement('input'),value=doc.createElement('span');input.id=id('delay'+name[0].toUpperCase()+name.slice(1));text.htmlFor=input.id;text.textContent=label;text.style.cssText='font-size:10px;width:54px';
   input.type='range';input.min=min;input.max=max;input.step=step;input.style.cssText='flex:1;min-width:20px;margin:8px 4px';value.id=input.id+'Val';value.style.cssText='font-size:10px;width:60px;text-align:right';
   const edit=new window.AionMidiSliderEdit(input);input.addEventListener('input',()=>{value.textContent=input.value;send('set',{parameter:name,value:Number(input.value)},`delay:${name}`);});
   controls.push({name,input,value,edit});row.append(text,input,value);module.querySelector('#'+id('native-delay-controls')).append(row);
  }
  module.addEventListener('keydown',e=>e.stopPropagation());onWindow('pagehide',()=>{alive=false;repeatIntent.clear();});
  const reveal=()=>{module.style.scrollMarginTop=`${Math.ceil(doc.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16}px`;module.scrollIntoView({block:'start',behavior:'instant'});};
  function update(){
   const s=current(),settings=target.state(s);if(!alive||!s||!settings)return;
   const owner=target.identity(s),ownerChanged=owner!==lastOwner;
   if(ownerChanged){lastOwner=owner;presetRejected=null;}
   const exactRepeats=target.capabilities?.exactRepeats!==false;
   const repeatOwner=target.repeatOwner?.(s)||null,track=repeatOwner?repeatOwner.track:null;
   const forcePreset=presetRejected===owner,ready=target.ready(s),disabled=target.kind==='input'&&!ready;
   titleEl.textContent=target.label(s);
   enabled.checked=!!settings.enabled;enabled.disabled=disabled;
   preset.disabled=disabled;
   if(target.syncField?target.syncField(preset,ownerChanged,forcePreset):true)preset.value=settings.preset??'';
   if(exactRepeats){
    if(track!==null&&!repeatIntent.owns(track,s,repeatOwner?.epoch)){mode.value=settings.repeatMode??'feedback';count.value=String(settings.repeatCount??1);}
    else if(track===null){mode.value=settings.repeatMode??'feedback';count.value=String(settings.repeatCount??1);}
    count.disabled=mode.value!=='exact';
   }else{
    repeatRow.style.display='none';count.disabled=true;
   }
   if(target.syncField?target.syncField(sync,ownerChanged,false):true)sync.checked=!!settings.values?.sync;
   sync.disabled=disabled;
   for(const c of controls){
    const number=Number(settings.values?.[c.name]??c.input.value);
    if(target.kind==='input'){
     if(ownerChanged)c.input.value=number;
     c.edit.update(number,false);
     c.value.textContent=Number(c.input.value).toFixed(2);
     c.input.disabled=disabled;
    }else{
     c.edit.update(number,!!s.midi?.bindings[147+window.AionMidiDelayParameters.indexOf(c.name)]);
     c.input.disabled=c.name==='repetitions'&&mode.value==='exact';
     c.value.textContent=number.toFixed(2);
    }
   }
  }
  const destroy=()=>{
   alive=false;repeatIntent.clear();
   for(const [type,handler]of windowListeners)if(typeof window.removeEventListener==='function')window.removeEventListener(type,handler);
   windowListeners.length=0;
   for(const c of controls)c.edit.destroy?.();
  };
  return {module,update,reveal,destroy,commandStarted:request=>repeatIntent.start(request),commandSettled:request=>repeatIntent.settle(request)};
 };
 window.AionDelayUI=({current,enqueue,equalizer})=>{
  let alive=true;const toggles=[];
  const target={
   kind:'loop',key:'delay',document:document,id:name=>name,mount:document.getElementById('fx-controls-container'),capabilities:{presets:true,exactRepeats:true},
   label:()=>`Loop ${equalizer.selectedTrack()+1} — DELAY (D)`,
   identity:s=>`${s?.generation??0}:${equalizer.selectedTrack()}`,
   state:s=>s?.tracks?.[equalizer.selectedTrack()]?.delay,
   ready:s=>!!s?.audioReady,
   dispatch:(action,data={},key)=>enqueue(equalizer.selectedTrack(),{action,...data},key),
   dispatchCommand:(request,key)=>enqueue(equalizer.selectedTrack(),request,key),
   repeatOwner:()=>({track:equalizer.selectedTrack()}),
   loopTrack:()=>equalizer.selectedTrack(),
   midiBound:(name,s)=>!!s.midi?.bindings[147+window.AionMidiDelayParameters.indexOf(name)],
   syncField:()=>true
  };
  const panel=window.AionDelayPanel({target,current,notify:()=>{}});
  window.addEventListener('pagehide',()=>{alive=false;});
  return {
   commandStarted:panel.commandStarted,commandSettled:panel.commandSettled,
   bindRow(row,id){const input=row.querySelector(`input[id$="-${id}-delay"]`);if(!input)return;input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle Delay';
    input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});equalizer.select(id);});const label=input.nextElementSibling;if(label)label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(id);panel.reveal();});toggles.push({input,track:id});
   },
   update(){panel.update();const s=current();if(!alive||!s)return;
    for(const t of toggles){t.input.checked=!!s.tracks[t.track]?.delay?.enabled;t.input.disabled=!s.audioReady;}
   }
  };
 };
})();
