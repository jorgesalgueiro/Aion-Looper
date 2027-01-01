// SPDX-License-Identifier: AGPL-3.0-only
// Original manual chain field; native owns routing and saved settings.
(()=>{
 window.AionChainPresetIntent=class {
  constructor({now=()=>Date.now()}={}){this.now=now;this.choices=new Map();}
  choose(track,preset,snapshot){const choice={track,preset,generation:snapshot.generation,epoch:snapshot.tracks[track].clearEpoch,deadline:this.now()+3000,started:false};this.choices.set(track,choice);return choice;}
  get(track,snapshot){const choice=this.choices.get(track);if(!choice)return null;
   if(choice.generation!==snapshot.generation||choice.epoch!==snapshot.tracks[track].clearEpoch||(!choice.started&&this.now()>choice.deadline)){this.choices.delete(track);return null;}return choice;}
  start(choice,snapshot){if(choice&&this.get(choice.track,snapshot)===choice)choice.started=true;}
  settle(choice){if(choice&&this.choices.get(choice.track)===choice)this.choices.delete(choice.track);}
  clear(track){this.choices.delete(track);}
 };
 window.AionSignalChainUI=({current,enqueue,enqueuePreset,select})=>{
  const fields=[],groups=[],presetFields=[];
  const intent=new window.AionChainPresetIntent();
  const baseKeys={Q:'eq',C:'compressor',A:'arpDelay',T:'distortion',F:'fuzz',O:'overdrive',D:'delay',B:'reverb',V:'machineReverb',K:'dusk',Z:'zigZ',G:'griz',H:'harmony'};
  // Chain letters come from the accepted registry: a registered file-defined
  // effect is addressable exactly like a built-in one, without extending the
  // built-in alphabet or hardcoding its letter here.
  const keyMap=snapshot=>{
   const keys={...baseKeys};
   for(const effect of Array.isArray(snapshot?.afx)?snapshot.afx:[]){
    if(effect&&typeof effect.letter==='string'&&effect.letter.length===1)keys[effect.letter]='afx-'+effect.letter.toLowerCase();
   }
   return keys;
  };
  const nodeKey=input=>input?input.dataset.effectKey||input.id.split('-').at(-1):'';
  const loopFxScope=container=>container?.id?.startsWith('live-')?'live-loop':'loop';
  function loopFxControlKey(active,group){
   if(!active||!group?.container||typeof group.container.contains!=='function'||!group.container.contains(active))return '';
   return nodeKey(active);
  }
  function loopFxFocusDescriptor(active,groups){
   if(!active)return null;
   for(const group of groups||[]){
    const key=loopFxControlKey(active,group);
    if(!key)continue;
    return {scope:loopFxScope(group.container),track:group.track,key};
   }
   return null;
  }
  const loopFxFocusEntry=(scope,track,key)=>({scope,track,key});
  // A changed group owns focus only when it previously contained an entry in
  // the focus's scope/track. Main and LIVE groups rebuild independently for the
  // same track; an unrelated changed group must not treat the focused placement
  // as removed and steal focus through its fallback.
  function loopFxFocusOwnsGroup(focus,previous){
   return !!(focus&&focus.key&&(previous||[]).some(item=>item&&item.scope===focus.scope&&item.track===focus.track));
  }
  function loopFxFocusDecision(focus,previous,next){
   if(!focus||!focus.key)return null;
   const matches=item=>item&&item.scope===focus.scope&&item.track===focus.track&&item.key===focus.key;
   if(previous&&!previous.some(matches))return null;
   return (next||[]).some(matches)?{scope:focus.scope,track:focus.track,key:focus.key}:null;
  }
  function loopFxFocusFallback(row){
   if(!row||typeof row.querySelector!=='function')return null;
   const field=row.querySelector('[aria-label="Loop FX Chain"]');
   if(field&&!field.disabled&&typeof field.focus==='function')return field;
   const summary=row.querySelector('select[aria-label="Apply FX Preset"]');
   if(summary&&!summary.disabled&&typeof summary.focus==='function')return summary;
   return null;
  }
  function focusLoopFxPlacement(focus,scope,targetGroups){
   if(!focus||!focus.key)return false;
   const group=(targetGroups||[]).find(item=>item.track===focus.track&&loopFxScope(item.container)===scope);
   const node=group?.nodes?.get(focus.key),input=node?.querySelector?.('input');
   const connected=node&&group?.container&&typeof group.container.contains==='function'&&group.container.contains(node);
   if(connected&&input&&!input.disabled&&typeof input.focus==='function'){
    input.focus({preventScroll:true});
    return true;
   }
   return false;
  }
  function restoreLoopFxFocus(focus,previous,next,groups){
   if(!loopFxFocusOwnsGroup(focus,previous))return;
   const destination=loopFxFocusDecision(focus,previous,next);
   if(destination&&focusLoopFxPlacement(destination,destination.scope,groups))return;
   const group=(groups||[]).find(item=>item.track===focus?.track&&loopFxScope(item.container)===focus?.scope);
   const fallback=loopFxFocusFallback(group?.row);
   if(fallback)fallback.focus({preventScroll:true});
  }
  // One route toggle per accepted registry letter, generated from the snapshot
  // (never a compiled list). The original loop card gets the same checkbox
  // affordance as a built-in effect.
  const ensureRegistrySpans=(container,track,prefix,snapshot)=>{
   for(const effect of Array.isArray(snapshot?.afx)?snapshot.afx:[]){
    if(!effect||typeof effect.letter!=='string'||effect.letter.length!==1)continue;
    const letter=effect.letter,key='afx-'+letter.toLowerCase();
    let span=[...container.children].find(node=>node.dataset?.afxLetter===letter);
    if(!span){
     span=document.createElement('span');
     span.dataset.afxLetter=letter;
     span.style.cssText='margin-right:8px;color:#4fd;white-space:nowrap';
     const input=document.createElement('input');
     input.type='checkbox';
     input.id=`${prefix}-${track}-afx-${letter}`;
     input.dataset.afxLetter=letter;
     input.dataset.effectKey=key;
     input.dataset.nativeControl='true';
     input.title='File-defined effect route (.afx)';
     const label=document.createElement('span');
     label.style.cssText='cursor:pointer;text-decoration:underline';
     label.textContent=String(effect.name).slice(0,8);
     label.title=String(effect.name);
     input.addEventListener('change',event=>{
      event.stopPropagation();
      const order=String(current()?.tracks[track]?.signalChain||'');
      let next;
      if(input.checked)next=order.includes(letter)?order:order+letter;
      else next=order.split('').filter(code=>code!==letter).join('');
      if(next)enqueue(track,next);
     });
     input.addEventListener('click',event=>{event.stopPropagation();select(track);});
     span.append(input,label);
     container.append(span);
    }
    const input=span.querySelector('input');
    const order=String(snapshot.tracks[track].signalChain);
    input.checked=order.includes(letter);
    input.disabled=!snapshot.audioReady;
    span.title=String(effect.name)+' ('+letter+')';
   }
  };
  return {
   presetStarted(choice){intent.start(choice,current());},
   presetSettled(choice){intent.settle(choice);},
   focusDescriptor(active){return loopFxFocusDescriptor(active,groups);},
   restoreTabFocus(focus,scope){return focusLoopFxPlacement(focus,scope,groups);},
   bindRow(row,track){
    const container=row.querySelector(`[id$="-fx-container-${track}"]`);
    if(container){
     const prefix=container.id.startsWith('live-')?'live-loop':'loop',template=document.createElement('div');
     template.innerHTML=window.AionLoopEffectsMarkup(track,prefix);
     // Keep original toggle nodes/listeners across reorder/omission. Populate
     // absent codes once, before the EQ/C binders attach their shared controls.
     for(const node of template.querySelectorAll('*'))for(const attr of [...node.attributes])if(attr.name.startsWith('on'))node.removeAttribute(attr.name);
     for(const key of Object.values(baseKeys))if(!container.querySelector(`[id$="-${key}"]`)){
      const input=template.querySelector(`[id$="-${key}"]`);input.disabled=true;input.title='Unavailable in this preview';container.append(input.parentElement);
     }
     ensureRegistrySpans(container,track,prefix,current());
     const nodes=new Map([...container.children].map(span=>[nodeKey(span.querySelector('input')),span]));
     groups.push({container,track,row,nodes,order:null});
    }
    const input=row.querySelector('[aria-label="Loop FX Chain"]');let toolbar=null;
    if(input){input.disabled=false;input.maxLength=256;input.dataset.nativeControl='true';
     input.title='Manual FX Chain — Q/C/A/T/O/F/D/B/K/Z/G available; H retains its position';
     input.addEventListener('click',e=>{e.stopPropagation();select(track);});
     input.addEventListener('keydown',e=>e.stopPropagation());
     input.addEventListener('change',e=>{e.stopPropagation();intent.clear(track);enqueue(track,input.value);});
     fields.push({input,track,rendered:input.value});toolbar=input.closest('.loop-track-fx-group')||input.parentElement;}
    if(!toolbar)toolbar=row.querySelector('.loop-track-fx-group')||row.querySelector('.loop-controls')||row;
    // Bind the preserved main-row selector in place. LIVE has no original
    // preset field, so add its counterpart inside the controls, below the header.
    let preset=row.querySelector('select[aria-label="Apply FX Preset"]');
    if(!preset&&toolbar){preset=document.createElement('select');preset.setAttribute('aria-label','Apply FX Preset');const blank=document.createElement('option');blank.value='';blank.textContent='CHAIN PRESET';preset.append(blank);toolbar.insertBefore(preset,input?input.nextSibling:toolbar.firstChild);}
    if(preset){preset.title='Factory Chain Preset (order only)';preset.dataset.nativeControl='true';preset.disabled=false;preset.addEventListener('change',e=>{e.stopPropagation();if(preset.value){const choice=intent.choose(track,preset.value,current());enqueuePreset(track,preset.value,choice);}});preset.addEventListener('click',e=>{e.stopPropagation();select(track);});preset.addEventListener('keydown',e=>e.stopPropagation());presetFields.push({select:preset,track});}
   },
   update(){
    const snapshot=current();if(!snapshot)return;
    const keys=keyMap(snapshot);
    for(let track=0;track<snapshot.tracks.length;++track)for(const prefix of ['loop','live-loop']){
     const container=document.getElementById(prefix+'-fx-container-'+track);if(!container||groups.some(g=>g.container===container))continue;
     const template=document.createElement('div');template.innerHTML=window.AionLoopEffectsMarkup(track,prefix);
     for(const node of template.querySelectorAll('*'))for(const attr of [...node.attributes])if(attr.name.startsWith('on'))node.removeAttribute(attr.name);
     for(const key of Object.values(baseKeys))if(!container.querySelector('[id$="-'+key+'"]')){const input=template.querySelector('[id$="-'+key+'"]');if(input){input.disabled=true;input.title='Unavailable in this preview';container.append(input.parentElement);}}
     ensureRegistrySpans(container,track,prefix,snapshot);
     const nodes=new Map([...container.children].map(span=>[nodeKey(span.querySelector('input')),span]));
     const row=container.closest?.('.loop')||document.getElementById(`${prefix}-${track}`);
     groups.push({container,track,row,nodes,order:null});
    }
    for(let i=groups.length-1;i>=0;--i){
     const group=groups[i];if(!group.container.isConnected){groups.splice(i,1);continue;}
     ensureRegistrySpans(group.container,group.track,group.container.id.startsWith('live-')?'live-loop':'loop',snapshot);
     // Keep detached nodes in the map: an omitted built-in must be re-addable
     // when the chain names it again, exactly like the original toggle grid.
     for(const span of [...group.container.children]){const key=nodeKey(span.querySelector('input'));if(key)group.nodes.set(key,span);}
     const order=snapshot.tracks[group.track].signalChain;const wanted=['reverse',...[...order].map(code=>keys[code]).filter(Boolean)];
     // Routed controls retain chain order. Unrouted registry toggles remain
     // visible afterwards so the user can add them from the loop card. Compare
     // the complete order once; never append them again on an unchanged poll.
     for(const effect of Array.isArray(snapshot.afx)?snapshot.afx:[]){
      const key=keys[effect?.letter];if(key&&!wanted.includes(key))wanted.push(key);
     }
     const current=[...group.container.children].map(span=>nodeKey(span.querySelector('input'))).filter(Boolean);
     if(!(order===group.order&&current.length===wanted.length&&current.every((key,i)=>key===wanted[i]))){
      const scope=loopFxScope(group.container);
      const focusRestore=loopFxFocusDescriptor(document.activeElement,groups);
      const focusPrevious=current.map(key=>loopFxFocusEntry(scope,group.track,key));
      const focusNext=wanted.map(key=>loopFxFocusEntry(scope,group.track,key));
      for(const [key,node] of group.nodes)if(!wanted.includes(key)&&node.parentElement===group.container)node.remove();
      let previous=null;
      for(const key of wanted){
       const node=group.nodes.get(key);if(!node)continue;
       const next=previous?previous.nextElementSibling:group.container.firstElementChild;
       if(next!==node)group.container.insertBefore(node,next);
       previous=node;
      }
      group.order=order;
      if(focusRestore)restoreLoopFxFocus(focusRestore,focusPrevious,focusNext,groups);
     }
    }
    for(let i=fields.length-1;i>=0;--i){
     const field=fields[i],{input,track}=field;if(!input.isConnected){fields.splice(i,1);continue;}
     // Tab focus alone is not an uncommitted draft. Keep a changed draft, but
     // allow a just-focused untouched field to follow a completed preset/CLI edit.
     input.disabled=!snapshot.audioReady;if(document.activeElement!==input||input.value===field.rendered){input.value=snapshot.tracks[track].signalChain;field.rendered=input.value;}
    }
    const curatedLoop=Array.isArray(snapshot.presetCatalog?.chain?.loop)?snapshot.presetCatalog.chain.loop:null;
    const legacyPresets=snapshot.chainPresets||[];
    // Curated grouped factory choices replace the flat legacy factory list in
    // the menu; user chain presets remain addressable by stable ID.
    const catalog=curatedLoop
     ?[...curatedLoop.map(p=>({kind:'factory',name:String(p?.name??''),order:String(p?.order??''),group:String(p?.group??'')})).filter(p=>p.name),
       ...legacyPresets.filter(p=>p&&(p.id!=null||p.kind==='user'||p.kind==='userChain'))]
     :legacyPresets;
    // Factory names keep their historical option value. User chain presets use a
    // distinct id namespace, so a name collision can never recall the wrong kind.
    const presetValue=p=>p&&p.id?'user:'+p.id:String(p?.name??'');
    for(let i=presetFields.length-1;i>=0;--i){
     const {select,track}=presetFields[i];if(!select.isConnected){presetFields.splice(i,1);continue;}
     // Rebuild on catalog identity/name/order/group changes, not only on count: a
     // renamed user preset keeps its id-based value but must refresh its label.
     const catalogKey=catalog.map(p=>[presetValue(p),String(p?.name??''),String(p?.order??''),String(p?.group??'')].join('\u0000')).join('\u0001');
     if(select.dataset.catalogKey!==catalogKey){
      select.dataset.catalogKey=catalogKey;while(select.options.length>1)select.remove(1);
      const groups=new Map();
      for(const p of catalog){
       const option=document.createElement('option');option.value=presetValue(p);option.textContent='[CHAIN] '+p.name;
       if(p.id)option.title='User chain preset: order only, keep effect settings';
       if(p.group){
        let group=groups.get(p.group);
        if(!group){group=document.createElement('optgroup');group.label=p.group;groups.set(p.group,group);select.append(group);}
        group.append(option);
       }else select.append(option);
      }
     }
     const order=snapshot.tracks[track].signalChain;const match=catalog.find(p=>p.order===order);
     const choice=intent.get(track,snapshot);select.value=choice?choice.preset:(match?presetValue(match):'');
     select.disabled=!snapshot.audioReady;
    }
   }
  };
 };
})();

// Original loop FULL PRESET selector. It sends ONE target/generation-scoped
// native fullPreset request and reports the exact admitted request's own
// pending/terminal evidence. A factory name is only displayed while the current
// settings still match the settings audio adopted for that request; any manual,
// MIDI or preset-ordered change invalidates the label instead of leaving a stale
// factory name behind. Window.AionFullPresetModel is presentation-only state so
// the unchanged-JS/controller regression can exercise it without a DOM.
(()=>{
 window.AionFullPresetModel=class {
  constructor({now=()=>Date.now()}={}){this.now=now;this.intents=new Map();this.labels=new Map();}
  // Native catalog order/names and availability come from the snapshot only.
  catalog(snapshot){
   const entries=Array.isArray(snapshot?.fullPresets)?snapshot.fullPresets:[];
   return entries.map(entry=>{const name=String(entry?.name??'');const available=!!entry?.available;
    return {value:name,group:String(entry?.group??''),label:available?'[FULL] '+name:'[FULL] '+name+' — unavailable',disabled:!available,
     title:available?'Load Complete Loop FX Preset':String(entry?.reason||'Unavailable in this native build'),
     reason:String(entry?.reason||'')};}).filter(entry=>entry.value);
  }
  option(snapshot,name){return this.catalog(snapshot).find(entry=>entry.value===name)||null;}
  // One shared presentation projection per snapshot poll. Mapping the native
  // catalog and serializing its visible option surface is identical for every row
  // rendered from that snapshot, so update() prepares this once and passes it to
  // each row. The key covers exactly the visible option fields (plus the reason
  // that feeds the title), so a changed name/order/availability/reason refreshes
  // the options instead of retaining stale text. option/begin still map afresh:
  // a gesture always validates the catalog it is being admitted against.
  catalogKey(catalog){
   return JSON.stringify(catalog.map(entry=>[entry.value,entry.disabled,entry.reason,entry.label,entry.title,entry.group||'']));
  }
  catalogView(snapshot){
   const catalog=this.catalog(snapshot);
   return {catalog,key:this.catalogKey(catalog)};
  }
  // One bounded local intent per track. Admission is never assumed here: begin
  // only records what the user selected and on which audio generation/clear epoch.
  begin(track,name,snapshot){
   const entry=this.option(snapshot,name);
   if(!entry||entry.disabled)return {rejected:true,error:entry?entry.reason||'Unavailable in this native build':'Unknown factory full preset'};
   if(!Array.isArray(snapshot?.tracks)||!snapshot.tracks[track])return {rejected:true,error:'Unknown loop'};
   const intent={track,name,generation:snapshot.generation,epoch:snapshot.tracks[track].clearEpoch,
    requestId:0,deadline:this.now()+8000,failed:'',timedOut:false,done:false,outcome:null};
   this.intents.set(track,intent);return intent;
  }
  current(track){return this.intents.get(track)||null;}
  // The command reply's request id is the only identity that can confirm later
  // evidence; a rejected command leaves requestId 0 and never borrows a terminal.
  // An id arriving after a submitting timeout re-opens one bounded confirmation
  // window instead of reviving a stored unconfirmed outcome.
  setRequest(intent,requestId){
   if(this.intents.get(intent.track)!==intent||intent.done||intent.failed)return false;
   intent.requestId=Number(requestId);intent.timedOut=false;intent.unknownDelivery=false;
   if(this.now()>=intent.deadline)intent.deadline=this.now()+2000;
   return true;
  }
  // The bridge dispatched the request but its completion never arrived (its own
  // five-second deadline or a transport exception after dispatch). This is NOT a
  // refusal: native may already have admitted and audibly applied the preset.
  // The bridge's request id only correlates its invoke with its own reply; it is
  // NOT the native admission id, so it must never be matched against
  // fullPresetTerminal. The exact admission identity is irretrievably lost here;
  // the honest result stays unconfirmed while a faster explicit gesture is allowed.
  lostDelivery(intent,transportId){
   if(this.intents.get(intent.track)!==intent||intent.done||intent.failed)return false;
   if(Number.isInteger(transportId)&&transportId>0)intent.transportId=transportId;
   intent.unknownDelivery=true;intent.timedOut=true;
   intent.deadline=Math.max(intent.deadline,this.now()+3000);
   return true;
  }
  fail(intent,reason){
   if(this.intents.get(intent.track)!==intent||intent.done)return;
   intent.failed=String(reason||'rejected');intent.done=true;
  }
  // The ordered page queue removed this still-unsent gesture (DEL, STOP ALL,
  // queue limit/expiry, generation reset). It never reached native admission, so
  // its exact outcome is a local cancellation rather than a fabricated terminal.
  abandon(intent,reason){
   if(this.intents.get(intent.track)!==intent||intent.done)return;
   intent.done=true;intent.outcome={phase:'terminal',status:'cancelled',
    reason:String(reason||'cancelled before dispatch'),accepted:false,audioReady:false,requestId:intent.requestId};
   this.labels.delete(intent.track);
  }
  // Current ownership of the audio state this intent was admitted against. This
  // is independent of any historical completion: a later clear or reprepare does
  // not rewrite what already happened, it only stops the intent from describing
  // the CURRENT target (label/status/selection).
  ownership(intent,snapshot){
   if(!snapshot||!Array.isArray(snapshot.tracks))return {valid:false,lifecycle:'unavailable'};
   if(snapshot.generation!==intent.generation)return {valid:false,lifecycle:'reconfigured'};
   const loop=snapshot.tracks[intent.track];
   if(!loop)return {valid:false,lifecycle:'unavailable'};
   if(loop.clearEpoch!==intent.epoch)return {valid:false,lifecycle:'cleared'};
   return {valid:true,lifecycle:'current'};
  }
  // Attach the CURRENT ownership to a retained/observed terminal outcome without
  // rewriting its historical status/audio facts. A 131-style ready completion is
  // still ready+audioReady after the loop is cleared; currentValid/lifecycle say
  // that the cleared target no longer owns it.
  observed(intent,outcome,snapshot){
   if(!outcome||outcome.phase!=='terminal')return outcome;
   const current=this.ownership(intent,snapshot);
   return {...outcome,currentValid:current.valid,lifecycle:current.lifecycle};
  }
  finish(intent,outcome,snapshot){
   if(this.intents.get(intent.track)!==intent)return;
   if(intent.done&&intent.outcome)return;
   intent.done=true;intent.outcome=outcome;
   const current=this.ownership(intent,snapshot);
   if(outcome?.phase==='terminal'&&outcome.status==='ready'&&outcome.accepted&&current.valid)
    // Identity only. The current factory label is derived later from the native
    // terminal's adopted settings identity; the settings present at this first
    // observation are never memorized as the preset's baseline. The label also
    // keeps its own generation/clear-epoch ownership so the latest intent's
    // epoch can never stand in for an older label.
    this.labels.set(intent.track,{name:intent.name,request:intent.requestId,target:intent.track,
     generation:intent.generation,epoch:intent.epoch});
   else if(['ready','superseded','adoptionRejected','cancelled','stale'].includes(outcome?.status)||(outcome?.audioReady&&!outcome?.accepted))
    // Audio committed this request but newer intent owns presentation, the target
    // moved, or the current lifecycle no longer owns it: no current factory label.
    this.labels.delete(intent.track);
   // A busy/rejected/unconfirmed request changed no settings; the previous
   // coherent label (and its exact completion fact) stays valid.
  }
  // Exact request/target/generation identity only. A later request or a retained
  // terminal of a different request is never accepted as this request's outcome.
  // A request's OWN completion is a historical fact and outranks current
  // generation/clear ownership; later lifecycle events only invalidate the
  // current label/status, never the proven audio result.
  classify(track,snapshot){
   const intent=this.intents.get(track);
   if(!intent)return null;
   if(intent.done&&intent.outcome)return this.observed(intent,intent.outcome,snapshot);
   if(intent.failed)return {phase:'rejected',status:'rejected',reason:intent.failed,requestId:intent.requestId};
   const terminal=snapshot?.fullPresetTerminal;
   if(intent.requestId&&terminal?.present&&terminal.request===intent.requestId){
    if(terminal.target!==track||terminal.generation!==intent.generation)
     return {phase:'unconfirmed',status:'unconfirmed',reason:'the terminal identity does not match this request',requestId:intent.requestId};
    return this.observed(intent,{phase:'terminal',status:String(terminal.status),
     accepted:!!terminal.accepted,audioReady:!!terminal.audioReady,requestId:intent.requestId},snapshot);
   }
   if(intent.unknownDelivery){
    // The bridge dispatched this request but its reply never arrived. Without a
    // matching terminal there is no proof of admission OR refusal, so the current
    // lifecycle cannot turn it into a fabricated no-audio cancellation. The
    // transport id is not a native identity and is never matched here.
    if(intent.requestId&&snapshot?.fullPresetPending&&snapshot.fullPresetRequest===intent.requestId
       &&snapshot.fullPresetTarget===track&&snapshot.fullPresetGeneration===intent.generation)
     return {phase:'pending',status:'preparing',requestId:intent.requestId};
    return {phase:'unconfirmed',status:'unconfirmed',
     reason:'the native reply was lost; the outcome is unconfirmed',requestId:intent.requestId};
   }
   const current=this.ownership(intent,snapshot);
   if(!intent.requestId){
    // Submitting/awaiting its admission identity. An early snapshot — including
    // another request's pending transaction or a retained old terminal — can
    // never finalize this live promise as a different request. A lifecycle change
    // before the reply is not proof the request was never admitted, so it stays
    // open for its own exact terminal instead of becoming a local cancellation.
    if(!current.valid)
     return {phase:'unconfirmed',status:'unconfirmed',
      reason:current.lifecycle==='cleared'?'the loop was cleared before admission was acknowledged'
       :current.lifecycle==='reconfigured'?'the audio configuration changed before admission was acknowledged'
       :'the target is unavailable before admission was acknowledged',requestId:0};
    if(this.now()>=intent.deadline){intent.timedOut=true;
     return {phase:'unconfirmed',status:'unconfirmed',reason:'the admission reply was not observed',requestId:0};}
    return {phase:'submitting',status:'queued',requestId:0};
   }
   // An acknowledged request with no retained completion of its own: the current
   // lifecycle decides, and no other request's terminal is borrowed.
   if(!current.valid)
    return {phase:'terminal',status:current.lifecycle==='reconfigured'?'stale':'cancelled',
     reason:current.lifecycle==='reconfigured'?'audio configuration changed'
      :current.lifecycle==='cleared'?'the loop was cleared':'the target is unavailable',
     accepted:false,audioReady:false,requestId:intent.requestId};
   if(snapshot.fullPresetPending){
    if(snapshot.fullPresetRequest===intent.requestId&&snapshot.fullPresetTarget===track&&snapshot.fullPresetGeneration===intent.generation)
     return {phase:'pending',status:'preparing',requestId:intent.requestId};
    return {phase:'unconfirmed',status:'unconfirmed',reason:'another request owns the preset transaction',requestId:intent.requestId};
   }
   if(this.now()>=intent.deadline){intent.timedOut=true;
    return {phase:'unconfirmed',status:'unconfirmed',reason:'no terminal result was observed',requestId:intent.requestId};}
   return {phase:'waiting',status:'preparing',requestId:intent.requestId};
  }
  // Settings identity shape shared by the current track snapshot and the native
  // terminal's adopted-settings baseline. This is not a preset compiler: both
  // sides are native snapshot values.
  settingsSignature(settings){
   if(!settings)return '';
   return JSON.stringify([settings.signalChain,settings.equalizer,settings.compressor,settings.drives,
    settings.delay,settings.reverb,settings.dusk,settings.zigZ,settings.griz,settings.arp]);
  }
  signature(track,snapshot){return this.settingsSignature(snapshot?.tracks?.[track]);}
  // The label needs BOTH the terminal identity it was adopted from and its OWN
  // current lifecycle identity (generation + clear epoch). A newer intent's epoch
  // never stands in for an older label. Invalidation is conservative: once any
  // fact stops matching the label is deleted and cannot reappear without a new
  // selection, even if identical settings are restored later.
  label(track,snapshot){
   const label=this.labels.get(track);if(!label)return '';
   const terminal=snapshot?.fullPresetTerminal;
   if(!terminal?.present||terminal.request!==label.request||terminal.target!==track
      ||terminal.generation!==label.generation
      ||!snapshot||snapshot.generation!==label.generation
      ||snapshot.tracks?.[track]?.clearEpoch!==label.epoch){
    this.labels.delete(track);return '';
   }
   // Independent proof that the CURRENT confirmed settings equal the candidate the
   // ready completion adopted. A missing/invalidated baseline is never a match;
   // a historical ready fact stays in the terminal snapshot but cannot label newer
   // manual/MIDI settings as the factory preset.
   if(terminal.settingsMatch===false||!terminal.settings
      ||this.settingsSignature(terminal.settings)!==this.signature(track,snapshot)){
    this.labels.delete(track);return '';
   }
   return label.name;
  }
  selectValue(track,snapshot){
   const intent=this.intents.get(track);
   // A pending selection shows its requested name only while the target it was
   // admitted against is still the CURRENT one; a clear/generation change stops
   // the name from describing the target without inventing its terminal.
   if(intent&&!intent.done&&!intent.failed&&!intent.timedOut&&this.ownership(intent,snapshot).valid)return intent.name;
   return this.label(track,snapshot);
  }
  clear(track){this.intents.delete(track);this.labels.delete(track);}
 };
 // Exact outcome wording is part of the UI contract: a definitive native refusal
 // keeps the native reason, while a dispatched request whose reply was lost must
 // never claim it was "not submitted" (native may already have applied it).
 window.AionFullPresetStatusText=state=>{
  if(!state)return '';
  if(state.phase==='submitting'||state.phase==='waiting')return 'queued';
  if(state.phase==='pending')return 'preparing';
  if(state.phase==='rejected')return 'not applied — '+(state.reason||'rejected by native');
  if(state.phase==='unconfirmed')return 'unconfirmed — check state';
  if(state.status==='ready')return 'ready';
  if(state.status==='superseded')return 'superseded — audio applied, newer edit kept';
  if(state.status==='adoptionRejected')return 'audio applied, adoption rejected';
  if(state.status==='busy')return 'busy';
  if(state.status==='cancelled')return 'cancelled';
  if(state.status==='stale')return 'stale';
  return state.status||'failed';
 };
 window.AionFullPresetUI=({rpc,current,select,notify,enqueue})=>{
  const model=new window.AionFullPresetModel();
  const rows=[];
  const statusText=window.AionFullPresetStatusText;
  // Map the bridge's explicit delivery contract onto presentation state. Only a
  // real correlated ok:false reply or a local never-dispatched failure becomes a
  // definitive refusal; a dispatched request without its reply stays unknown.
  const handleTransportError=(intent,error)=>{
   const transport=error&&typeof error==='object'?error.aionTransport:null;
   if(transport&&transport.dispatched===true){
    model.lostDelivery(intent,transport.requestId);
    notify('The native reply was lost; the full preset outcome is unconfirmed. Check the loop state before retrying.');
    return 'unconfirmed';
   }
   const reason=error&&error.message?error.message:'Full preset command failed';
   model.fail(intent,reason);notify(reason);return 'rejected';
  };
  const statusColor=wanted=>wanted==='ready'?'#0f0':(wanted.startsWith('ready')||wanted==='preparing'||wanted.startsWith('superseded')||wanted.startsWith('busy')||wanted.startsWith('audio applied')?'#ff0':'#f66');
  const render=(row,snapshot,view)=>{
   const {catalog,key}=view;
   if(!row.interacting&&row.catalogKey!==key){
    const previous=row.control.value;while(row.control.options.length>1)row.control.remove(1);
    const groups=new Map();
    for(const entry of catalog){
     const option=document.createElement('option');option.value=entry.value;option.textContent=entry.label;
     option.disabled=entry.disabled;option.title=entry.title;
     if(entry.group){
      let group=groups.get(entry.group);
      if(!group){group=document.createElement('optgroup');group.label=entry.group;groups.set(entry.group,group);row.control.append(group);}
      group.append(option);
     }else row.control.append(option);
    }
    row.catalogKey=key;row.control.value=previous;
   }
   const state=model.classify(row.track,snapshot);
   if(state&&!model.current(row.track)?.done&&['terminal','rejected'].includes(state.phase))
    model.finish(model.current(row.track),state,snapshot);
   // The select is a committed-choice control, not a free-text draft: a refused
   // or superseded gesture must not leave its name displayed while the admitted
   // request owns the target. While the control owns focus (including keyboard
   // navigation inside an open native popup before change commits), polling must
   // not rewrite its value and disturb the highlighted option.
   if(!row.interacting)row.control.value=model.selectValue(row.track,snapshot);
   const currentLabel=model.label(row.track,snapshot);
   // Historical vs current: a proven ready completion stays truthful even when
   // the target was cleared/reconfigured afterwards, but it must say so instead of
   // presenting a current "ready"/factory label that no longer describes the
   // target. A settings edit with intact ownership shows nothing.
   const lifecycleNote=state?.phase==='terminal'&&state?.currentValid===false
    ?(state.lifecycle==='cleared'?' — loop cleared since this commit'
      :state.lifecycle==='reconfigured'?' — audio configuration changed since this commit'
      :state.lifecycle==='unavailable'?' — target unavailable since this commit':'')
    :'';
   const text=statusText(state)+lifecycleNote;
   const shown=state?.phase==='terminal'&&state?.status==='ready'&&!currentLabel&&!lifecycleNote?'':text;
   row.status.textContent=shown;row.status.style.color=statusColor(shown);
   row.status.title=state?.reason?String(state.reason):shown;
  };
  const apply=(track,name)=>{
   const snapshot=current();if(!snapshot)return;
   // Audio-generation readiness only. A paused/stopped engine still admits the
   // native request; its exact terminal is then reported honestly instead of
   // being refused by a frame-age heuristic.
   if(!snapshot.audioReady){notify('Audio is not running; the full preset was not submitted');return;}
   // A snapshot can lag the admission reply by one poll; the local active intent
   // is the earlier admission's ownership and must not be replaced by a gesture
   // the native side is going to refuse as busy.
   const prior=model.current(track);
   if(snapshot.fullPresetPending||(prior&&!prior.done&&!prior.failed&&!prior.timedOut)){notify('A full preset is already being applied; wait for its outcome');return;}
   const intent=model.begin(track,name,snapshot);
   if(intent.rejected){notify(intent.error);return;}
   const generation=snapshot.generation;
   // The ordered page queue runs older scoped edits before this request and lets
   // DEL/STOP/queue-limit retire it through the existing bounded cancellation
   // rules. One selection still produces exactly one native request.
   const dispatch=()=>model.current(track)===intent?{action:'fullPreset',track,name,generation,intent}:null;
   if(enqueue){enqueue(dispatch,{track,abandon:reason=>model.abandon(intent,reason)});return;}
   // Standalone module fallback (the product page always passes the queue).
   try{
    rpc({operation:'fullPreset',action:'apply',track,name,generation}).then(reply=>{
     if(model.current(track)!==intent)return;
     if(!reply?.ok){model.fail(intent,reply?.error||'Full preset command was rejected');notify(reply?.error||'Full preset command was rejected');return;}
     model.setRequest(intent,reply.requestId);
    }).catch(error=>{if(model.current(track)===intent)handleTransportError(intent,error);});
   }catch(error){handleTransportError(intent,error);}
  };
  return {
   bindRow(row,track){
    const control=row.querySelector('select[aria-label="Load Complete Loop FX Preset"]');
    if(!control)return;
    control.dataset.nativeControl='true';control.disabled=false;
    control.title='Load Complete Loop FX Preset from the native factory catalog';
    const status=document.createElement('span');status.className='native-full-preset-status';
    status.setAttribute('role','status');status.setAttribute('aria-live','polite');
    status.style.cssText='font-size:10px;margin-left:4px;white-space:nowrap';
    control.insertAdjacentElement('afterend',status);
    const entry={row,control,status,track,catalogKey:'',interacting:false};
    control.addEventListener('click',event=>{event.stopPropagation();select(track);});
    control.addEventListener('keydown',event=>event.stopPropagation());
    control.addEventListener('focus',()=>{entry.interacting=true;});
    control.addEventListener('pointerdown',()=>{entry.interacting=true;});
    control.addEventListener('blur',()=>{entry.interacting=false;});
    control.addEventListener('change',event=>{
     event.stopPropagation();
     if(control.value)apply(track,control.value);else model.clear(track);
     entry.interacting=false;
     // A committed change that was refused/cleared restores the model value
     // immediately even while the select keeps focus after the gesture.
     if(document.activeElement===control)control.value=model.selectValue(track,current());
    });
    rows.push(entry);
    const snapshot=current();
    if(snapshot)render(rows.at(-1),snapshot,model.catalogView(snapshot));
   },
   update(){
    const snapshot=current();if(!snapshot)return;
    // At most one catalog map/key preparation for the whole multi-row update.
    // Prepare lazily so an update with no connected rows does no presentation work.
    let view=null;
    for(let i=rows.length-1;i>=0;--i){
     const row=rows[i];if(!row.control.isConnected){rows.splice(i,1);continue;}
     if(!view)view=model.catalogView(snapshot);
     render(row,snapshot,view);
    }
   },
   handleTransportError,
   model
  };
 };
})();
