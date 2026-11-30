// SPDX-License-Identifier: AGPL-3.0-only
// Original manual chain field; native owns routing and saved settings.
(()=>{
 window.AionSignalChainUI=({current,enqueue,enqueuePreset,select})=>{
  const fields=[],groups=[],presetFields=[];
  const keys={Q:'eq',C:'compressor',A:'arpDelay',T:'distortion',F:'fuzz',O:'overdrive',D:'delay',B:'reverb',V:'machineReverb',K:'dusk',Z:'zigZ',G:'griz',H:'harmony'};
  return {
   bindRow(row,track){
    const container=row.querySelector(`[id$="-fx-container-${track}"]`);
    if(container){
     const prefix=container.id.startsWith('live-')?'live-loop':'loop',template=document.createElement('div');
     template.innerHTML=window.AionLoopEffectsMarkup(track,prefix);
     // Keep original toggle nodes/listeners across reorder/omission. Populate
     // absent codes once, before the EQ/C binders attach their shared controls.
     for(const node of template.querySelectorAll('*'))for(const attr of [...node.attributes])if(attr.name.startsWith('on'))node.removeAttribute(attr.name);
     for(const key of Object.values(keys))if(!container.querySelector(`[id$="-${key}"]`)){
      const input=template.querySelector(`[id$="-${key}"]`);input.disabled=true;input.title='Unavailable in this preview';container.append(input.parentElement);
     }
     const nodes=new Map([...container.children].map(span=>[span.querySelector('input').id.split('-').at(-1),span]));
     groups.push({container,track,nodes,order:null});
    }
    const input=row.querySelector('[aria-label="Loop FX Chain"]');let toolbar=null;
    if(input){input.disabled=false;input.maxLength=256;input.dataset.nativeControl='true';
     input.title='Manual FX Chain — Q/C/A/T/O/F/D/B available; other codes retain their position';
     input.addEventListener('click',e=>{e.stopPropagation();select(track);});
     input.addEventListener('keydown',e=>e.stopPropagation());
     input.addEventListener('change',e=>{e.stopPropagation();enqueue(track,input.value);});
     fields.push({input,track});toolbar=input.closest('.loop-track-fx-group')||input.parentElement;}
    if(!toolbar)toolbar=row.querySelector('.loop-track-fx-group')||row.querySelector('.loop-track-controls')||row;
    let preset=toolbar&&toolbar.querySelector('select[aria-label="Loop FX Chain Preset"]');
    if(!preset&&toolbar){preset=document.createElement('select');preset.setAttribute('aria-label','Loop FX Chain Preset');preset.title='Factory Chain Preset (order only)';preset.dataset.nativeControl='true';const blank=document.createElement('option');blank.value='';blank.textContent='CHAIN PRESET';preset.append(blank);toolbar.insertBefore(preset,input?input.nextSibling:toolbar.firstChild);}
    if(preset){preset.disabled=false;preset.addEventListener('change',e=>{e.stopPropagation();if(preset.value)enqueuePreset(track,preset.value);});preset.addEventListener('click',e=>e.stopPropagation());presetFields.push({select:preset,track});}
   },
   update(){
    const snapshot=current();if(!snapshot)return;
    for(let track=0;track<snapshot.tracks.length;++track)for(const prefix of ['loop','live-loop']){
     const container=document.getElementById(prefix+'-fx-container-'+track);if(!container||groups.some(g=>g.container===container))continue;
     const template=document.createElement('div');template.innerHTML=window.AionLoopEffectsMarkup(track,prefix);
     for(const node of template.querySelectorAll('*'))for(const attr of [...node.attributes])if(attr.name.startsWith('on'))node.removeAttribute(attr.name);
     for(const key of Object.values(keys))if(!container.querySelector('[id$="-'+key+'"]')){const input=template.querySelector('[id$="-'+key+'"]');if(input){input.disabled=true;input.title='Unavailable in this preview';container.append(input.parentElement);}}
     const nodes=new Map([...container.children].map(span=>{const input=span.querySelector('input');return [input?input.id.split('-').at(-1):'',span];}));
     groups.push({container,track,nodes,order:null});
    }
    for(let i=groups.length-1;i>=0;--i){
     const group=groups[i];if(!group.container.isConnected){groups.splice(i,1);continue;}
     const order=snapshot.tracks[group.track].signalChain;const wanted=['reverse',...[...order].map(code=>keys[code])];
     const current=[...group.container.children].map(span=>{const input=span.querySelector('input');return input?input.id.split('-').at(-1):'';});
     if(order===group.order&&current.length===wanted.length&&current.every((key,i)=>key===wanted[i]))continue;
     for(const [key,node] of group.nodes)if(!wanted.includes(key))node.remove();
     for(const key of wanted){const node=group.nodes.get(key);if(node)group.container.append(node);}
     group.order=order;
    }
    for(let t=0;t<snapshot.tracks.length;++t){
     for(const prefix of ['#loop-','#live-loop-']){const input=document.querySelector(prefix+t+' [aria-label="Loop FX Chain"]');if(!input)continue;input.disabled=!snapshot.audioReady;if(document.activeElement!==input)input.value=snapshot.tracks[t].signalChain;}
    }
    const catalog=snapshot.chainPresets||[];
    for(const {select,track} of presetFields){
     if(select.options.length!==catalog.length+1){while(select.options.length>1)select.remove(1);for(const p of catalog){const option=document.createElement('option');option.value=p.name;option.textContent='[CHAIN] '+p.name;select.append(option);}}
     const order=snapshot.tracks[track].signalChain;const match=catalog.find(p=>p.order===order);
     select.value=match?match.name:'';
     select.disabled=!snapshot.audioReady;
    }
   }
  };
 };
})();
