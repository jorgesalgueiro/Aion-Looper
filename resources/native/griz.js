// SPDX-License-Identifier: AGPL-3.0-only
// Original G controls; presentation only, shared native owner.
(()=>{
 const fields=[['rate','Rate',.1,20,.1,4],['wave','Wave',0,3,1,1],['depth','Depth',0,1,.01,.8],['bias','Bias',0,1,.01,.5],['drive','Drive',1,50,.1,10],['vcfMode','Mode',0,2,1,0],['makeup','Makeup',0,4,.1,1],['slewLimit','Slew',0,1,.01,0],['mix','Mix',0,1,.01,1]];
 const presets=['default','slow-grind','fast-chop','bandpass-sweep','stutter','vinyl-crackle'];
 window.AionGrizUI=({current,equalizer,enqueue})=>{
  let alive=true;const controls=[],toggles=[];
  const module=document.createElement('div');module.id='native-griz-panel';module.className='retro-module';module.style.borderColor='gray';
  const header=document.createElement('div');header.className='module-header';header.style.color='gray';
  const title=document.createElement('span');title.id='native-griz-title';title.textContent='GRISTLEIZER (G)';
  const label=document.createElement('label'),enabled=document.createElement('input');enabled.type='checkbox';enabled.id='native-griz-enabled';label.append(enabled,document.createTextNode(' griz'));header.append(title,label);
  const content=document.createElement('div');content.className='module-content';
  const presetRow=document.createElement('div');presetRow.className='preset-row effect-preset-row';
  const preset=document.createElement('select');preset.className='effect-preset-select';preset.id='sel_griz';preset.setAttribute('aria-label','Griz Preset');
  for(const name of ['',...presets]){const option=document.createElement('option');option.value=name;option.textContent=name||'-- Select --';preset.append(option);}
  const reset=document.createElement('button');reset.type='button';reset.id='native-griz-reset';reset.textContent='Reset';presetRow.append(preset,reset);
  const rows=document.createElement('div');rows.id='native-griz-controls';content.append(presetRow,rows);module.append(header,content);document.getElementById('fx-controls-container').append(module);
  const send=(action,data={},key)=>enqueue(equalizer.selectedTrack(),{action,...data},key);
  preset.addEventListener('change',()=>{if(preset.value)send('preset',{preset:preset.value});});enabled.addEventListener('change',()=>send('toggle'));reset.addEventListener('click',()=>send('reset'));
  preset.disabled=enabled.disabled=reset.disabled=true;
  for(const [name,text,min,max,step,initial] of fields){
   const row=document.createElement('div');row.className='slider-container';row.style.cssText='display:flex;align-items:center;gap:4px;margin-bottom:20px';
   const label=document.createElement('label'),input=document.createElement('input'),value=document.createElement('span');input.id='griz'+name[0].toUpperCase()+name.slice(1);label.htmlFor=input.id;label.textContent=text;label.style.cssText='font-size:10px;width:54px';
   input.type='range';input.min=min;input.max=max;input.step=step;input.value=initial;input.disabled=true;input.setAttribute('aria-label',text);input.style.cssText='flex:1;min-width:20px;margin:8px 4px';value.id=input.id+'Val';value.style.cssText='font-size:10px;width:60px;text-align:right';
   const edit=new window.AionMidiSliderEdit(input);input.addEventListener('input',()=>{value.textContent=input.value;send('set',{parameter:name,value:Number(input.value)},'griz:'+name);});
   input.addEventListener('dblclick',()=>send('set',{parameter:name,value:initial},'griz:'+name));controls.push({name,input,value,edit});row.append(label,input,value);rows.append(row);
  }
  module.addEventListener('keydown',e=>e.stopPropagation());window.addEventListener('pagehide',()=>{alive=false;});
  return {
   bindRow(row,id){const input=row.querySelector('input[id$="-'+id+'-griz"]');if(!input)return;input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle Griz';input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});equalizer.select(id);});const label=input.nextElementSibling;if(label)label.addEventListener('click',e=>{e.stopPropagation();equalizer.select(id);module.style.scrollMarginTop=(Math.ceil(document.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16)+'px';module.scrollIntoView({block:'start',behavior:'instant'});});toggles.push({input,track:id});},
   update(){const s=current(),track=equalizer.selectedTrack(),t=s?.tracks?.[track],settings=t?.griz;if(!alive||!settings)return;const ready=!!s.audioReady&&!t.grizBusy;title.textContent='Loop '+(track+1)+' — GRISTLEIZER (G)'+(t.grizFailed?' — restore failed: Reset to recover':'');enabled.checked=!!settings.enabled;preset.value=settings.preset||'';preset.disabled=enabled.disabled=!ready||!!t.grizFailed;reset.disabled=!ready;
    for(const [p,c]of controls.entries()){const n=Number(settings.values[c.name]);c.edit.update(n,!!s.midi?.bindings[170+p]);c.value.textContent=String(n);c.input.disabled=!ready||!!t.grizFailed;}
    for(const toggle of toggles){toggle.input.checked=!!s.tracks?.[toggle.track]?.griz?.enabled;toggle.input.disabled=!s.audioReady||!!s.tracks?.[toggle.track]?.grizFailed;}
   }
  };
 };
})();
