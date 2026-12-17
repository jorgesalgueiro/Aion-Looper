const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const root=path.resolve(__dirname,'..');
require('./TapTempoControllerTests.cjs');
require('./InputDrivePresetRejection.cjs');
// Retain the failing real-WebView2 delayed-preset case at the ownership layer
// too: old completions, cancelled queues and clear epochs cannot revive choices.
{const scope={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/signal-chain.js'),'utf8'),scope);
 let time=0;const state={generation:3,tracks:[{clearEpoch:4},{clearEpoch:8}]};
 const owner=new scope.window.AionChainPresetIntent({now:()=>time});
 const a=owner.choose(0,'Master Glue',state);assert.equal(owner.get(0,state),a);owner.start(a,state);time=9000;assert.equal(owner.get(0,state),a,'in-flight choice survives delayed native receipt');
 const b=owner.choose(0,'Vocal Air',state);owner.settle(a);assert.equal(owner.get(0,state),b,'old completion cannot erase newer choice');owner.start(b,state);owner.settle(b);assert.equal(owner.get(0,state),null,'completion or rejection releases choice');
 const c=owner.choose(0,'Master Glue',state);time+=3001;assert.equal(owner.get(0,state),null,'cancelled unsent choice expires');owner.start(c,state);assert.equal(owner.get(0,state),null,'late dispatch cannot revive expired intent');
 owner.choose(0,'Master Glue',state);assert.equal(owner.get(0,{...state,generation:4}),null,'reprepare retires intent');
 owner.choose(0,'Master Glue',state);assert.equal(owner.get(0,{...state,tracks:[{clearEpoch:5},state.tracks[1]]}),null,'DEL invalidates choice');
 owner.choose(0,'Master Glue',state);const other=owner.choose(1,'Vocal Air',state);owner.clear(0);assert.equal(owner.get(0,state),null);assert.equal(owner.get(1,state),other,'manual edit releases only its track');
 console.log('PASS: chain preset intent retains delayed choices with revision-safe completion, expiry, manual edit and generation/clear fencing');}
// Repeat selectors synchronize with CLI/presets after exact GUI completion,
// without treating focus as ownership or letting older callbacks retire a newer
// coalesced choice. Queue cancellation/expiry must not leave an eternal shadow.
{const scope={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/delay.js'),'utf8'),scope);
 let time=0;const state={generation:7,tracks:[{clearEpoch:2},{clearEpoch:3}]};
 const owner=new scope.window.AionDelayRepeatIntent({now:()=>time});
 assert(!owner.owns(0,state));const a={repeatMode:'exact',repeatCount:2},b={repeatMode:'exact',repeatCount:10};
 owner.choose(0,state,a);assert(owner.owns(0,state));time=3000;assert(owner.owns(0,state));time=3001;assert(!owner.owns(0,state),'unsent expiry uses the queue deadline boundary');owner.start(a);assert(!owner.owns(0,state),'obsolete dispatch cannot revive expired intent');
 owner.choose(0,state,a);owner.start(a);time+=9000;assert(owner.owns(0,state),'in-flight lifetime belongs to existing native reply/receipt deadlines');
 owner.choose(0,state,b);owner.settle(a);assert(owner.owns(0,state),'old success/error cannot drop newer rapid selection');owner.start(b);owner.settle(b);assert(!owner.owns(0,state),'success or rejection releases local shadow');
 owner.choose(0,state,a);assert(!owner.owns(1,state),'changing selected loop releases display ownership');owner.start(a);assert(!owner.owns(0,state),'old-track callback cannot revive ownership');
 owner.choose(0,state,a);owner.start(a);assert(!owner.owns(0,{...state,generation:8}),'audio reprepare invalidates local intent');
 owner.choose(0,state,a);assert(!owner.owns(0,{...state,tracks:[{clearEpoch:3},state.tracks[1]]}),'DEL/reset epoch invalidates local intent');
 owner.choose(0,state,a);owner.clear();owner.settle(a);assert(!owner.owns(0,state),'editor closure clears intent');
 console.log('PASS: Delay repeat GUI intent preserves rapid choices and releases on completion, rejection, expiry, track/generation/clear and editor close');}
// Exercise the production send function too: every early return/error/receipt
// outcome must release only its own repeat selection in the finally path.
(async()=>{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const from=source.indexOf('        async function sendDelay('),to=source.indexOf('        async function sendArp(',from);assert(from>=0&&to>from);
 for(const outcome of ['disabled','transport','rejected','receipt-error','success']){
  const calls=[],request={action:'repeats',repeatMode:'exact',repeatCount:3};
  const context={delay:{commandStarted:r=>{assert.equal(r,request);calls.push('start');},commandSettled:r=>{assert.equal(r,request);calls.push('settle');}},enabled:()=>outcome!=='disabled',snapshot:{generation:7},error:'',pending:null,rpc:async()=>{if(outcome==='transport')throw Error('transport');return {ok:outcome!=='rejected',error:'rejected',requestId:101};}};
  const send=vm.runInNewContext(source.slice(from,to)+'\nsendDelay',context);
  const result=send(0,request).then(()=>null,e=>e);
  if(outcome==='receipt-error'||outcome==='success'){
   for(let n=0;n<10&&!context.pending;++n)await Promise.resolve();assert(context.pending,'production receipt wait established');assert.equal(context.pending.id,101);assert.equal(context.pending.delayTrack,0);
   if(outcome==='success')context.pending.resolve();else context.pending.reject(Error('receipt-error'));
  }
  const error=await result;if(['transport','rejected','receipt-error'].includes(outcome))assert.equal(error?.message,outcome);else assert.equal(error,null);
  assert.deepEqual(calls,['start','settle'],outcome+' releases its GUI intent');
 }
 console.log('PASS: production Delay send releases repeat ownership on disabled audio, transport rejection, native rejection and receipt success/error');
 // Project-name editing keeps local text through a newer input edit, delayed
 // acknowledgments and stale polls. Ownership is released only when the polled
 // native revision reaches the accepted revision; a newer native owner wins.
 {
  const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
  const begin=source.indexOf('        // PROJECT_NAME_EDITOR_BEGIN');
  const end=source.indexOf('        // PROJECT_NAME_EDITOR_END',begin);
  assert(begin>=0&&end>begin,'Locate the production project-name editor');
  const factory=source.slice(source.indexOf('\n',begin)+1,end);
  const nameContext={};
  vm.runInNewContext(factory+'\nglobalThis.createProjectNameEditor=createProjectNameEditor;',nameContext);
  const listeners={};
  const field={value:'',addEventListener(type,fn){(listeners[type]??=[]).push(fn);}};
  const fire=type=>{for(const fn of listeners[type]||[])fn();};
  const commit=()=>{let promise;for(const fn of listeners.change||[])promise=fn();return promise;};
  let shown={projectName:'base',projectNameRevision:1},active=false;
  const requests=[],resolvers=[],status={textContent:''};
  const editor=nameContext.createProjectNameEditor(field,status,()=>shown,
      request=>{requests.push(request);return new Promise(resolve=>resolvers.push(resolve));},
      ()=>active);
  const resolve=value=>resolvers.shift()(value);
  field.value='first';fire('input');
  const first=commit();
  assert.equal(requests.length,1);assert.equal(requests[0].projectName,'first');
  field.value='second';fire('input');
  resolve({ok:true,projectName:'first',projectNameRevision:2});
  await first;
  assert(editor.isDirty(),'delayed ack cannot release newer typing');
  editor.sync();
  assert.equal(field.value,'second','stale poll cannot replace newer typing');
  field.value='accepted';fire('input');
  const accepted=commit();
  resolve({ok:true,projectName:'accepted',projectNameRevision:3});
  await accepted;
  assert(editor.isDirty(),'accepted reply stays pending for matching telemetry');
  editor.sync();
  assert.equal(field.value,'accepted','stale poll cannot replace an accepted local name');
  shown={projectName:'accepted',projectNameRevision:3};
  editor.sync();
  assert(!editor.isDirty(),'matching native revision releases local ownership');
  shown={projectName:'stale old',projectNameRevision:2};
  editor.sync();
  assert.equal(field.value,'accepted','out-of-order older poll cannot replace current text');
  shown={projectName:'accepted',projectNameRevision:3};
  field.value='mine';fire('input');
  const mine=commit();
  resolve({ok:true,projectName:'mine',projectNameRevision:4});
  await mine;
  shown={projectName:'other',projectNameRevision:5};
  editor.sync();
  assert(!editor.isDirty(),'newer native owner supersedes a pending local ack');
  assert.equal(field.value,'other','superseded local text follows the newer native name');
  field.value='flush me';fire('input');
  const flushing=editor.flush();
  resolve({ok:true,projectName:'flush me',projectNameRevision:6});
  await flushing;
  assert(editor.isDirty(),'LOAD flush stays pending until telemetry');
  editor.sync();
  assert.equal(field.value,'flush me','stale poll after LOAD flush keeps the flushed text');
  shown={projectName:'flush me',projectNameRevision:6};
  editor.sync();
  assert(!editor.isDirty(),'LOAD flush clears only after matching telemetry');
  const requestCount=requests.length;
  await editor.flush();
  assert.equal(requests.length,requestCount,'clean LOAD flush sends nothing');
  field.value='will fail';fire('input');
  const failing=commit();
  field.value='newer than failure';fire('input');
  resolve({ok:false,error:'rejected'});
  await failing;
  assert(editor.isDirty(),'failed older edit cannot release newer typing');
  assert.equal(status.textContent,'');
  editor.sync();
  assert.equal(field.value,'newer than failure');
  const failingCurrent=commit();
  resolve({ok:false,error:'rejected'});
  await failingCurrent;
  assert(!editor.isDirty(),'rejected current edit releases local ownership');
  assert.equal(field.value,'flush me','rejected edit restores the native owner');
  assert.equal(status.textContent,'rejected');
  // Audit: reverting to the last snapshot is still a new intent when an older
  // name command is in flight. Snapshot equality cannot acknowledge that edit.
  {
   const handlers={},pending=[],calls=[];
   const reverted={value:'base',addEventListener(type,fn){handlers[type]=fn;}};
   const reverting=nameContext.createProjectNameEditor(reverted,{textContent:''},
       ()=>({projectName:'base',projectNameRevision:1}),
       request=>{calls.push(request);return new Promise(resolve=>pending.push(resolve));},()=>false);
   reverted.value='first';handlers.input();
   const older=handlers.change();
   reverted.value='base';handlers.input();
   const newer=handlers.change();
   assert.equal(calls.length,2,'reverting to a stale snapshot must supersede an in-flight name edit');
   pending[0]({ok:true,projectName:'first',projectNameRevision:2});
   pending[1]({ok:true,projectName:'base',projectNameRevision:3});
   await Promise.all([older,newer]);
   assert(reverting.isDirty(),'reverted name waits for its own telemetry');
  }
  // A revert after the earlier reply was accepted but before telemetry observed
  // it is still newer intent; the still-old snapshot cannot acknowledge it.
  {
   const handlers={},pending=[],calls=[];let shown={projectName:'base',projectNameRevision:1};
   const field={value:'',addEventListener(type,fn){handlers[type]=fn;}};
   const editor=nameContext.createProjectNameEditor(field,{textContent:''},()=>shown,
       request=>{calls.push(request);return new Promise(resolve=>pending.push(resolve));},()=>false);
   field.value='first';handlers.input();const first=handlers.change();
   pending.shift()({ok:true,projectName:'first',projectNameRevision:2});await first;
   editor.sync();
   assert(editor.isDirty(),'accepted edit stays pending until its telemetry is observed');
   field.value='base';handlers.input();const revert=handlers.change();
   assert.equal(calls.length,2,'revert after an unpolled acceptance still supersedes it');
   pending.shift()({ok:true,projectName:'base',projectNameRevision:3});await revert;
   editor.sync();
   assert(editor.isDirty(),'stale snapshot equality cannot confirm the reverted edit');
   shown={projectName:'base',projectNameRevision:3};editor.sync();
   assert(!editor.isDirty(),'reverted edit releases at its own observed revision');
  }
  // LOAD flush must admit a revert typed while an older name command is in
  // flight, even though the snapshot still equals the reverted text.
  {
   const handlers={},pending=[],calls=[];
   const field={value:'',addEventListener(type,fn){handlers[type]=fn;}};
   const editor=nameContext.createProjectNameEditor(field,{textContent:''},
       ()=>({projectName:'base',projectNameRevision:1}),
       request=>{calls.push(request);return new Promise(resolve=>pending.push(resolve));},()=>false);
   field.value='first';handlers.input();const first=handlers.change();
   field.value='base';handlers.input();
   editor.sync();
   assert(editor.isDirty(),'in-flight edit blocks stale snapshot equality');
   const flushing=editor.flush();
   assert.equal(calls.length,2,'LOAD flush dispatches the pending revert');
   assert.equal(calls[1].projectName,'base');
   pending[0]({ok:true,projectName:'first',projectNameRevision:2});
   pending[1]({ok:true,projectName:'base',projectNameRevision:3});
   await Promise.all([first,flushing]);
   assert(editor.isDirty(),'flushed revert waits for matching telemetry');
   editor.sync();
   assert(editor.isDirty(),'stale poll cannot release the flushed revert');
  }
  // An older reply can arrive after newer typing but before that typing blurs.
  // Its applied revision still invalidates the stale snapshot, even though its
  // local edit identity is obsolete.
  {
   const handlers={},pending=[],calls=[];
   const field={value:'base',addEventListener(type,fn){handlers[type]=fn;}};
   const editor=nameContext.createProjectNameEditor(field,{textContent:''},
       ()=>({projectName:'base',projectNameRevision:1}),
       request=>{calls.push(request);return new Promise(resolve=>pending.push(resolve));},()=>false);
   field.value='first';handlers.input();const older=handlers.change();
   field.value='base';handlers.input();
   pending[0]({ok:true,projectName:'first',projectNameRevision:2});await older;
   editor.sync();
   assert(editor.isDirty(),'obsolete local reply still fences stale telemetry before newer blur');
   const flush=editor.flush();
   assert.equal(calls.length,2,'LOAD flush preserves newer typing after an obsolete reply');
   pending[1]({ok:true,projectName:'base',projectNameRevision:3});await flush;
  }
  // The same obsolete-reply ordering must dispatch the newer typing through
  // change/blur as a real native command, not merely stay dirty.
  {
   const handlers={},pending=[],calls=[];
   const field={value:'base',addEventListener(type,fn){handlers[type]=fn;}};
   const editor=nameContext.createProjectNameEditor(field,{textContent:''},
       ()=>({projectName:'base',projectNameRevision:1}),
       request=>{calls.push(request);return new Promise(resolve=>pending.push(resolve));},()=>false);
   field.value='first';handlers.input();const older=handlers.change();
   field.value='base';handlers.input();
   pending[0]({ok:true,projectName:'first',projectNameRevision:2});await older;
   editor.sync();
   assert(editor.isDirty(),'obsolete local reply fences stale telemetry before blur');
   const newer=handlers.change();
   assert.equal(calls.length,2,'blur after an obsolete reply sends the newer name intent');
   assert.equal(calls[1].projectName,'base');
   pending[1]({ok:true,projectName:'base',projectNameRevision:3});await newer;
  }
  // A transport-unknown command may still have reached the native owner. While
  // that is true, snapshot equality cannot release newer unsent typing either.
  {
   const handlers={},pending=[],calls=[];
   const field={value:'',addEventListener(type,fn){handlers[type]=fn;}};
   const editor=nameContext.createProjectNameEditor(field,{textContent:''},
       ()=>({projectName:'base',projectNameRevision:1}),
       request=>{calls.push(request);return new Promise((resolve,reject)=>pending.push({resolve,reject}));},()=>false);
   field.value='first';handlers.input();const older=handlers.change();
   field.value='base';handlers.input();
   pending[0].reject(Error('transport'));await older;
   editor.sync();
   assert(editor.isDirty(),'transport-unknown command blocks snapshot equality');
   const revert=handlers.change();
   assert.equal(calls.length,2,'undelivered older intent cannot suppress the revert');
   pending[1].resolve({ok:true,projectName:'base',projectNameRevision:3});await revert;
  }
  console.log('PASS: project-name edit identity survives delayed acknowledgments, stale polls, newer native owners, LOAD flush and rejection');
 }
})().catch(error=>{console.error(error);process.exitCode=1;});
// Run the actual production acknowledgment block. A CLI/other controller can
// advance the global request ID before this editor observes its own outcome.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const from=source.indexOf('                if(pending) {');
 const to=source.indexOf('                refresh();scheduler.pump();',from);
 assert(from>=0&&to>from,'Locate the production pending-result policy');
 const policy=source.slice(from,to);let cases=0;
 for(const id of [1,2**32+17])for(const offset of [-1,0,1])for(const rejected of [false,true])for(const generation of [7,8]){
  const calls=[],context={pending:{id,generation:7,deadline:100,resolve:()=>calls.push('success'),reject:e=>calls.push(e.message)},
   reply:{generation,lastRequestId:id+offset,rejected},Date:{now:()=>0},error:''};
  vm.runInNewContext(policy,context);++cases;
  if(generation!==7)assert.deepEqual(calls,['Audio configuration changed']);
  else if(offset<0){assert.deepEqual(calls,[]);assert(context.pending);}
  else if(offset===0)assert.deepEqual(calls,[rejected?'Action is unavailable in the current loop state':'success']);
  else {assert.equal(calls.length,1);assert.match(calls[0],/outcome.*superseded/i,'A later controller outcome cannot resolve or reject our action as its own');}
 }
 console.log(`PASS: production exact-request GUI acknowledgment across ${cases} generation/older/exact/superseded/full-width cases`);
}
{const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),native);const sync=new native.window.AionMidiMode();
 assert.equal(sync.observe({revision:0,modeRevision:0,mode:0}),'normal');
 const first=sync.begin(),second=sync.begin();sync.ack(first,1);assert.equal(sync.observe({revision:1,modeRevision:1,mode:1}),null,'Earlier mode reply cannot overwrite a newer keyboard gesture');
 sync.ack(second,2);assert.equal(sync.observe({revision:1,modeRevision:1,mode:1}),null,'Old audio snapshot stays behind newest acknowledgement fence');
 assert.equal(sync.observe({revision:2,modeRevision:2,mode:2}),'substitute');assert.equal(sync.observe({revision:2,modeRevision:3,mode:1}),'overdub','Subsequent hardware mode reaches UI');
 const failed=sync.begin();sync.fail(failed);assert.equal(sync.observe({revision:2,modeRevision:3,mode:1}),'overdub','Failed edit restores authoritative mode');
 console.log('PASS: MIDI/UI mode acknowledgement fence, stale reply/snapshot protection, hardware updates and failure recovery');}
// Learned sliders update while focused; only an active drag/key owns their value.
{const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),native);
 const target=()=>({listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);},send(type,event={}){for(const fn of this.listeners[type]||[])fn(event);}});
 const element=target(),events=target();element.value=1;let focus=element;
 const edit=new native.window.AionMidiSliderEdit(element,{events,active:()=>focus});
 edit.update(2,false);assert.equal(element.value,1);edit.update(2,true);assert.equal(element.value,2,'Focused bound slider follows hardware');
 element.send('pointerdown',{button:2,pointerId:2});edit.update(0,true);assert.equal(element.value,0,'Right-click does not hold a drag');
 element.send('pointerdown',{button:0,pointerId:3});edit.update(2,true);assert.equal(element.value,0,'Drag protected');events.send('pointerup',{pointerId:4});edit.update(2,true);assert.equal(element.value,0);events.send('pointerup',{pointerId:3});edit.update(2,true);assert.equal(element.value,2);
 element.send('keydown',{code:'ArrowLeft'});element.send('keydown',{code:'ArrowLeft'});edit.update(0,true);assert.equal(element.value,2,'Key repeat protected');events.send('keyup',{code:'ArrowLeft'});edit.update(0,true);assert.equal(element.value,0);
 for(const end of ['pointercancel','lostpointercapture','blur']){element.send('pointerdown',{button:0,pointerId:5});(end==='lostpointercapture'?element:events).send(end,{pointerId:5});edit.update(1,true);assert.equal(element.value,1);}
 focus=null;edit.update(2,false);assert.equal(element.value,2);
 console.log('PASS: focused learned sliders follow MIDI; drag/key/repeat/cancel/blur and unassigned focus behavior retained');}
// Merge confirmations follow successful native commits, never stale editor
// snapshots or a source/destination replacement while the prompt is pending.
{const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 let snapshot={generation:1,tracks:[{mergeSerial:0,clearEpoch:0},{waveformId:8,clearEpoch:2,state:'playing'}]},timers=[],clears=[],prompts=[];
 const notice=new native.window.AionMerge({current:()=>snapshot,schedule:fn=>timers.push(fn),confirm:m=>(prompts.push(m),true),clear:(...v)=>clears.push(v)});
 notice.observe(snapshot);
 const committed=serial=>({...snapshot,generation:1,tracks:[{mergeSerial:serial,clearEpoch:0,mergeSource:1,mergeSourceWaveform:8,mergeSourceClearEpoch:2},snapshot.tracks[1]]});
 snapshot=committed(1);notice.observe(snapshot);notice.observe(snapshot);assert.equal(timers.length,1);timers.shift()();assert.equal(prompts[0],'Merge successful. Clear Source Loop 2?');assert.deepEqual(clears,[[0,1,1]]);
 snapshot=committed(2);notice.observe(snapshot);snapshot={...snapshot,tracks:[snapshot.tracks[0],{waveformId:9,clearEpoch:3,state:'playing'}]};timers.shift()();assert.equal(clears.length,1,'Replacement source is never cleared');
 snapshot={...snapshot,tracks:[snapshot.tracks[0],{waveformId:8,clearEpoch:2,state:'playing'}]};snapshot=committed(3);notice.observe(snapshot);snapshot={...snapshot,generation:2};timers.shift()();assert.equal(clears.length,1,'Generation cancels old prompt');notice.observe(snapshot);assert.equal(timers.length,0,'Reload/bootstrap never replays a prior completion');
 snapshot={...snapshot,generation:1};notice.observe(snapshot);snapshot=committed(4);notice.observe(snapshot);snapshot={...snapshot,tracks:[{mergeSerial:0,clearEpoch:1},snapshot.tracks[1]]};timers.shift()();assert.equal(clears.length,1,'Destination DEL cancels confirmation');
 snapshot=committed(5);notice.observe(snapshot);notice.confirm=()=>false;timers.shift()();assert.equal(clears.length,1,'Declining keeps source');
 snapshot=committed(6);notice.observe(snapshot);notice.cancel();timers.shift()();assert.equal(clears.length,1,'STOP ALL cancels scheduled confirmation');
 snapshot=committed(7);notice.observe(snapshot);snapshot={...snapshot,tracks:[{...snapshot.tracks[0],waveformId:999},snapshot.tracks[1]]};timers.shift()();assert.equal(clears.length,1,'Undo/new destination PCM cancels earlier confirmation');
 snapshot=committed(8);notice.observe(snapshot);notice.confirm=()=>{snapshot={...snapshot,generation:99};return true;};timers.shift()();assert.equal(clears.length,1,'Recheck after blocking confirmation');
 // A native queued source represents the original playing loop before its grid.
 // Source PCM/clear ownership remains required before AND after the dialog.
 for(const initial of ['queued','stopping'])for(const after of ['queued','playing','stopping','stopped','recording']){
  snapshot={generation:1,tracks:[{mergeSerial:0,clearEpoch:0},{waveformId:8,clearEpoch:2,state:initial}]};
  const localTimers=[],localClears=[];
  const local=new native.window.AionMerge({current:()=>snapshot,schedule:fn=>localTimers.push(fn),confirm:()=>{snapshot.tracks[1].state=after;return true;},clear:(...v)=>localClears.push(v)});
  local.observe(snapshot);snapshot=committed(10);local.observe(snapshot);localTimers.shift()();
  assert.equal(localClears.length,after==='recording'?0:1,'Queued confirmation rechecks current source ownership after modal dialog');
 }
 console.log('PASS: merge success-only confirmation, exact text, repeat/reload/generation/DEL/source replacement and post-dialog guards');}
const original=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8').replace(/\r\n/g,'\n');
const adapter=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8');
for(const name of ['createEffectToggleHTML','generateEffectsControlsHTML','getLoopAction','generateLoopHTML']) {
    const start=original.indexOf('    static '+name+'('),end=original.indexOf('\n    }',start)+6;
    assert(start>=0 && adapter.includes(original.slice(start,end)), 'original markup method changed: '+name);
}
const scales=fs.readFileSync(path.join(root,'resources/ui/Modules/scales.js'),'utf8').replace(/\r\n/g,'\n');
const markerStart=scales.indexOf('    static renderTimelineMarkers() {'),markerEnd=scales.indexOf('\n    }',markerStart)+6;
assert(adapter.includes(scales.slice(markerStart,markerEnd).replace(/[ \t]+$/gm,'')),'Original sync timeline marker method changed');
const context={window:{}};vm.runInNewContext(adapter,context);
const snapshot={sampleRate:48000,tracks:Array.from({length:20},()=>({state:'empty',length:0,volume:1,feedback:0.8,muted:false}))};
let cards=context.window.AionLoopMarkup(snapshot,'normal');
assert.equal(cards.length,20);
assert(!cards[0].includes('undefined'),'Native view model must fill original renderer fields');
assert(cards[0].includes('Loop 1: RECORD'));
snapshot.tracks[0]={...snapshot.tracks[0],state:'playing',length:48000};
cards=context.window.AionLoopMarkup(snapshot,'overdub');assert(cards[0].includes('Loop 1: OVERDUB'));
cards=context.window.AionLoopMarkup(snapshot,'substitute');assert(cards[0].includes('Loop 1: REPLACE'));
snapshot.tracks[0].state='recording';cards=context.window.AionLoopMarkup(snapshot,'normal');assert(cards[0].includes('Loop 1: FINISH'));
for(const file of ['bridge.js','looper.js'])new vm.Script(fs.readFileSync(path.join(root,'resources/native',file),'utf8'),{filename:file});
const looperSource=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
assert(looperSource.includes('loop-load-button')&&looperSource.includes("operation:'chooseLoopFile'"),
    'Native empty-loop LOAD control uses the shared picker admission path');
console.log('PASS: original loop markup retained, 20 cards, record/finish/overdub/substitute presentation, native LOAD wiring and script syntax');

const callbacks=new Map(),events=[];
const keyboardContext={window:{},setTimeout,clearTimeout};
vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),keyboardContext);
let timerId=0;
const keyboard=new keyboardContext.window.AionPerformance({track:()=>({}),action:i=>events.push(['action',i]),hold:i=>events.push(['hold',i]),mode:m=>events.push(['mode',m]),stop:()=>events.push(['stop']),retrigger:()=>events.push(['retrigger']),halfSpeed:()=>events.push(['half']),history:redo=>events.push(['history',redo]),multiply:()=>events.push(['multiply']),metronome:()=>events.push(['metronome'])},{set:fn=>{callbacks.set(++timerId,fn);return timerId;},clear:id=>callbacks.delete(id)});
const key=(code,key,extra={})=>({code,key,target:{tagName:'BODY'},preventDefault(){},...extra});
keyboard.down(key('Digit1','1'));assert.deepEqual(events.pop(),['action',0]);
keyboard.down(key('Digit1','1',{repeat:true}));assert.equal(events.length,0);
keyboard.up(key('Digit1','!'));assert.equal(callbacks.size,0);
keyboard.down(key('Digit0',')',{shiftKey:true}));assert.deepEqual(events.pop(),['action',19]);
[...callbacks.values()][0]();assert.deepEqual(events.pop(),['hold',19]);
keyboard.up(key('Digit0','0'));assert.equal(callbacks.size,0);
for(const e of [key('Equal','+'),key('Minus','-'),key('Space',' '),key('Slash','/'),key('KeyH','h')])keyboard.down(e);
assert.deepEqual(events.splice(0),[['mode','overdub'],['mode','substitute'],['stop'],['retrigger'],['half']]);
keyboard.down(key('Digit2','2',{target:{tagName:'INPUT'}}));keyboard.down(key('Digit2','2',{ctrlKey:true}));assert.equal(events.length,0);
keyboard.down(key('Digit3','3'));keyboard.cancel();assert.equal(callbacks.size,0);
for(const extra of [{ctrlKey:true},{metaKey:true,shiftKey:true},{ctrlKey:true,repeat:true}])keyboard.down(key('KeyZ','z',extra));
assert.deepEqual(events.splice(0),[['action',2],['history',false],['history',true],['history',false]]);
keyboard.down(key('KeyZ','z',{ctrlKey:true,target:{tagName:'INPUT'}}));assert.equal(events.length,0);
keyboard.down(key('KeyN','n'));assert.deepEqual(events.pop(),['metronome']);
for(const extra of [{repeat:true},{ctrlKey:true},{target:{tagName:'INPUT'}}])keyboard.down(key('KeyN','n',extra));assert.equal(events.length,0,'N repeat/modifier/editing guards');
keyboard.down(key('Backslash','\\'));assert.deepEqual(events.pop(),['multiply']);
keyboard.down(key('Backslash','\\',{target:{tagName:'INPUT'}}));assert.equal(events.length,0);
keyboard.press(4,'pointer:8');assert.deepEqual(events.pop(),['action',4]);
keyboard.press(4,'pointer:8');assert.equal(events.length,0,'Pointer duplicate is ignored');
keyboard.release('pointer:8');assert.equal(callbacks.size,0,'Pointer release cancels hold');
keyboard.press(4,'pointer:9');assert.deepEqual(events.pop(),['action',4]);[...callbacks.values()][0]();assert.deepEqual(events.pop(),['hold',4]);keyboard.cancel();assert.equal(callbacks.size,0);
let heldClock=0;const delayed=[];const delayedKeyboard=new keyboardContext.window.AionPerformance({track:()=>({}),action:i=>delayed.push(['action',i]),hold:i=>delayed.push(['hold',i])},{set:()=>1,clear(){},now:()=>heldClock});
delayedKeyboard.press(0,'pointer:1');heldClock=650;delayedKeyboard.release('pointer:1');delayedKeyboard.release('pointer:1');assert.deepEqual(delayed.splice(0),[['action',0],['hold',0]],'Delayed timer fallback performs exactly one real hold');
delayedKeyboard.press(1,'pointer:2');heldClock+=1000;delayedKeyboard.release('pointer:2',true);assert.deepEqual(delayed.splice(0),[['action',1]],'Pointer cancellation never invents a delayed hold');
delayedKeyboard.press(2,'Digit3');heldClock+=1000;delayedKeyboard.cancel();assert.deepEqual(delayed.splice(0),[['action',2]],'Blur/panic cancel never fires delayed holds');
const strictBrowserTimers={window:{},setTimeout:function(){'use strict';if(this?.set)throw new TypeError('Illegal invocation');return 1;},clearTimeout:function(){'use strict';if(this?.clear)throw new TypeError('Illegal invocation');}};
vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),strictBrowserTimers);
const browserKeys=new strictBrowserTimers.window.AionPerformance({track:()=>({}),action(){},hold(){}});browserKeys.press(0,'mouse');browserKeys.release('mouse');browserKeys.press(0,'mouse');browserKeys.cancel();assert.equal(browserKeys.presses.size,0,'Browser timer receiver and release cleanup');
// Cross-product guards against timer callbacks observing unrelated later states.
const phases=['empty','armed','recording','playing','stopped','overdubbing','substituting','finalizing','multiplying','queued','stopping'];
const holdPairs=new Map([
 ['stopped:playing','stopImmediate'],['stopped:stopping','stopImmediate'],
 ['playing:playing','stopImmediate'],['playing:stopping','stopImmediate'],
 ['stopping:playing','stopImmediate'],['stopping:stopping','stopImmediate']
]);
for(const start of phases)for(const end of phases)assert.equal(keyboardContext.window.AionPerformance.holdAction(start,end),holdPairs.get(`${start}:${end}`)||null,`Hold ${start} -> ${end}`);
let origin='recording',originNow=0;const heldOrigins=[],originTimers=new Map();let originTimer=0;
const originKeys=new keyboardContext.window.AionPerformance({track:()=>({state:origin}),action(){origin='playing';},hold:(id,start)=>heldOrigins.push(start)},{set:fn=>{originTimers.set(++originTimer,fn);return originTimer;},clear:id=>originTimers.delete(id),now:()=>originNow});
originKeys.press(0,'pointer:origin');[...originTimers.values()][0]();originKeys.release('pointer:origin');
origin='queued';originKeys.press(0,'Digit1');origin='stopped';originNow=650;originKeys.release('Digit1');
assert.deepEqual(heldOrigins,['recording','queued'],'Timer and delayed-release paths retain the state before the short action');
// Boundary tests use elapsed monotonic time, including deferred/early timers.
const Performance=keyboardContext.window.AionPerformance;
for(const initial of phases)for(const current of phases)assert.equal(Performance.deleteAction(initial,current),['playing','stopping'].includes(initial)&&['playing','stopping','stopped'].includes(current)?'clear':null);
for(const duration of [599,600,850,3999,4000,4001]) {
 let clock=0;const calls=[];
 const gesture=new Performance({track:()=>({state:'playing'}),action(){},hold:()=>calls.push('cut'),erase:()=>calls.push('delete')},{set:()=>1,clear(){},now:()=>clock});
 gesture.press(0,'mouse');clock=duration;gesture.release('mouse');gesture.release('mouse');
 assert.deepEqual(calls,duration<600?[]:duration<4000?['cut']:['cut','delete'],'Release boundary '+duration);
}
let modeClock=0,modeDelete=0,deleteAllowed=false;
const modePress=new Performance({track:()=>({state:'playing'}),canDelete:()=>deleteAllowed,action(){deleteAllowed=true;},hold(){},erase(){modeDelete++;}},{set:()=>1,clear(){},now:()=>modeClock});
modePress.press(0,'mouse');modeClock=5000;modePress.release('mouse');assert.equal(modeDelete,0,'OVERDUB/REPLACE intent cannot become delete if mode changes during a hold');
let deleteClock=0;const deleteTimers=new Map(),deleteCalls=[];let deleteId=0;
const deleteKeys=new Performance({track:()=>({state:'playing'}),action(){},hold(){},erase:()=>deleteCalls.push('delete')},{set:(fn,delay)=>{const id=++deleteId;deleteTimers.set(id,{fn:()=>{deleteTimers.delete(id);fn();},delay});return id;},clear:id=>deleteTimers.delete(id),now:()=>deleteClock});
deleteKeys.press(0,'mouse');const earlyDelete=[...deleteTimers.values()].find(t=>t.delay===4000);deleteClock=3999;earlyDelete.fn();assert.deepEqual(deleteCalls,[],'No deletion at 3999ms even if timer fires early');
deleteClock=4000;[...deleteTimers.values()].find(t=>t.delay===1).fn();deleteKeys.release('mouse');assert.deepEqual(deleteCalls,['delete'],'4s timer/release deletes once');assert.equal(deleteTimers.size,0);
for(const cancel of [false,true]){deleteClock=0;deleteKeys.press(0,'mouse');deleteClock=5000;if(cancel)deleteKeys.cancel();else deleteKeys.release('mouse',true);assert.equal(deleteCalls.length,1,'Blur/cancel never recovers deletion');assert.equal(deleteTimers.size,0);}
console.log('PASS: reference keyboard loop keys, shifted bank, modes, stop, retrigger, long-press, repeat/focus/blur guards');

snapshot.tracks[0]={...snapshot.tracks[0],pan:10,playbackRate:0.5};
cards=context.window.AionLoopMarkup(snapshot,'normal');
assert(cards[0].includes('0.50x')&&cards[0].includes('value="10"'),'Original pan and speed values must use native state');

// Execute the original name handler and Loop.clear, stubbing only browser IO.
const nameOracle={window:{},document:{createElement:()=>({}),head:{appendChild(){}},getElementById:()=>null},effects:{},FACTORY_EFFECTS:{},console,setTimeout,clearTimeout};
vm.createContext(nameOracle);vm.runInContext(original,nameOracle);
const nameHandler=/class="track-name"[\s\S]*?oninput="([^"]+)"/.exec(original)?.[1];assert(nameHandler);
vm.runInContext(`const state={loops:[],soloState:{active:false},playingSources:{},undoStack:[],redoStack:[],isRecording:false};state.loops=[new Loop(0)];`,nameOracle);
// Use a function body so the unchanged handler receives the original input receiver.
nameOracle.rename=vm.runInContext('(function(value){const event={stopPropagation(){}};return (function(){'+nameHandler.replaceAll('${index}','0')+';return state.loops[0].name;}).call({value});})',nameOracle);
for(const value of ['', 'Guitarra Á 1 + 😀', '<tag> " &', 'a'.repeat(4096)])assert.equal(nameOracle.rename(value),value,'Original input name semantics');
assert.equal(vm.runInContext("state.loops[0].clear();state.loops[0].name",nameOracle),'','Original DEL clears the name');
nameOracle.rename('Nome antes de STOP ALL Á');
assert.equal(vm.runInContext("globalThis.AudioEngine={currentTime:0};state.samplers=[];UIManager.updateLoop=()=>{};LoopManager.stopAll();state.loops[0].name",nameOracle),'Nome antes de STOP ALL Á','Unchanged original STOP ALL preserves names');


// The unchanged name input is text, including when markup is initially rebuilt.
for(const name of ['', 'Guitarra Á 1 + 😀', '<tag> " &', 'a'.repeat(4096)]) {
 snapshot.tracks[0].name=name;
 const named=context.window.AionLoopMarkup(snapshot,'normal')[0];
 const escape=name.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;');
 assert(named.includes('class="track-name" value="'+escape+'"'),'Native name must use the original escaped input');
}
snapshot.tracks[0].name='';

// Exercise the same scheduler shipped in the native editor, with delayed audio acknowledgements.
(async()=>{
 // Execute the original long-action handler, retaining its safe clear/cut semantics.
 // Playback holds retain the user-confirmed quick-delete workflow; recording and
 // cancellation holds remain scoped to their original gesture.
 const actionStart=original.indexOf('    static async handleAction('),actionEnd=original.indexOf('\n    }',actionStart)+6;
 assert(actionStart>=0&&actionEnd>actionStart,'Original main action method found');
 for(const phase of ['stopped','playing','stopping']) {
   const referenceCalls=[],loop={state:phase,playRequest:0,clear:()=>referenceCalls.push('clear'),stop:()=>referenceCalls.push('stopImmediate')};
   const handler=vm.runInNewContext('('+original.slice(actionStart,actionEnd).replace('static async handleAction','async function')+')',{
     state:{loops:[loop]},AudioEngine:{resume:async()=>true},EffectManager:{setActiveTab(){}},window:{}
   });
   await handler.call({transportGeneration:0},0,'long');
   assert.equal(referenceCalls[0],phase==='stopped'?keyboardContext.window.AionPerformance.deleteAction('playing','stopped'):keyboardContext.window.AionPerformance.holdAction(phase,phase),'Unchanged-JS clear/cut intent with user-requested 4s delete: '+phase);
 }
 console.log('PASS: unchanged-JS long-action clear/cut intent, 121 native hold-state pairs, latched timer/release origins');
 const Queue=keyboardContext.window.AionCommandQueue;
 let ready=true,clock=0,release,state='empty';const sent=[],errors=[];
 const queue=new Queue({ready:()=>ready,now:()=>clock,notify:e=>errors.push(e),run:async c=>{
   sent.push(c);await new Promise(r=>release=r);state=c;
 }});
 const settle=async()=>{for(let i=0;i<8;++i)await Promise.resolve();};
 // A hold that has entered the message queue must still be cancellable.
 let holdReady=false,holdTime=0;const heldSent=[];
 const heldQueue=new Queue({ready:()=>holdReady,notify(){},run:async c=>heldSent.push(c)});
 const heldPerformance=new Performance({track:()=>({state:'playing'}),action(){},hold(){},erase:(id,start,valid)=>heldQueue.enqueue(()=>!valid||valid()?'clear':null)},{set:()=>1,clear(){},now:()=>holdTime});
 heldPerformance.press(0,'mouse');holdTime=4000;heldPerformance.release('mouse');heldPerformance.cancel();
 holdReady=true;await heldQueue.pump();await settle();
 assert.deepEqual(heldSent,[],'Blur after a 4s release must invalidate a deletion still waiting in the queue');
 for(const cancellation of ['none','blur','pointer','track','otherTrack']) {
   let runnable=false,time=0;const dispatched=[];
   const pendingQueue=new Queue({ready:()=>runnable,notify(){},run:async c=>dispatched.push(c)});
   const pendingKeys=new Performance({track:()=>({state:'playing'}),action(){},hold:(id,start,valid)=>pendingQueue.enqueue(()=>valid()?'cut':null),erase:(id,start,valid)=>pendingQueue.enqueue(()=>valid()?'clear':null)},{set:()=>1,clear(){},now:()=>time});
   pendingKeys.press(0,'mouse');time=4000;pendingKeys.release('mouse',cancellation==='pointer');
   if(cancellation==='blur')pendingKeys.cancel();
   if(cancellation==='track')pendingKeys.cancelTrack(0);
   if(cancellation==='otherTrack')pendingKeys.cancelTrack(1);
   runnable=true;await pendingQueue.pump();await settle();
   assert.deepEqual(dispatched,['none','otherTrack'].includes(cancellation)?['cut','clear']:[],'Queued hold cancellation: '+cancellation);
 }
 // A track clear invalidates old holds without cancelling another track's hold.
 const activeTimers=new Map();let activeId=0;
 const activeKeys=new Performance({track:()=>({state:'playing'}),action(){},hold(){},erase(){}},{set:fn=>{activeTimers.set(++activeId,fn);return activeId;},clear:id=>activeTimers.delete(id)});
 activeKeys.press(0,'Digit1');activeKeys.press(1,'Digit2');activeKeys.cancelTrack(0);
 assert.equal(activeTimers.size,2);assert.equal(activeKeys.presses.size,1);assert(activeKeys.presses.has('Digit2'));activeKeys.cancel();assert.equal(activeTimers.size,0);

 // Exercise the production erase binding: a held STOP is a real track clear.
 const looperSource=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const eraseBinding=looperSource.slice(looperSource.indexOf('            erase:'),looperSource.indexOf('            mode:next'));
 let eraseReady=false,eraseTime=0;const eraseSent=[];
 const eraseQueue=new Queue({ready:()=>eraseReady,notify(){},run:async c=>eraseSent.push(c)});
 const eraseContext={window:keyboardContext.window,scheduler:eraseQueue,snapshot:{tracks:[{state:'playing'}]}};
 const productionErase=vm.runInNewContext('({'+eraseBinding+'}).erase',eraseContext);
 const eraseKeys=new Performance({track:()=>({state:'playing'}),action(){},hold(){},erase:productionErase},{set:()=>1,clear(){},now:()=>eraseTime});
 eraseContext.keyboard=eraseKeys;
 eraseKeys.press(0,'Digit1');const oldHold=eraseKeys.presses.get('Digit1').valid;
 eraseKeys.press(0,'Numpad1');const overlappingHold=eraseKeys.presses.get('Numpad1').valid;
 eraseQueue.enqueue(()=>Queue.wait,{track:1});eraseQueue.enqueue(()=>({action:'record',track:0}),{track:0});
 eraseTime=4000;eraseKeys.release('Digit1');eraseReady=true;await eraseQueue.pump();await settle();
 assert.equal(eraseSent.length,1,'Four-second STOP bypasses finalization and supersedes old track actions');
 assert.equal(eraseSent[0].action,'clear');assert.equal(oldHold(),false,'Committed hold deletion invalidates old track holds');
 assert.equal(overlappingHold(),false,'Deletion also invalidates a second physical hold on the same track');
 assert.equal(eraseKeys.presses.size,0,'Deleting a track clears all its active timers');
 assert.equal(eraseQueue.items.length,1,'Another track wait is retained');
 eraseReady=false;eraseKeys.press(0,'Digit1');eraseTime+=4000;eraseKeys.release('Digit1');eraseKeys.cancel();
 eraseReady=true;await eraseQueue.pump();await settle();assert.equal(eraseSent.length,1,'Blur still cancels a promoted hold deletion');
 // An ineligible or already-cancelled gesture must not discard valid queued work.
 eraseQueue.reset();eraseReady=false;eraseQueue.enqueue(()=>'keep',{track:0});
 eraseContext.snapshot.tracks[0].state='recording';productionErase(0,'playing',()=>true);
 eraseContext.snapshot.tracks[0].state='playing';productionErase(0,'playing',()=>false);
 productionErase(0,'recording',()=>true);
 assert.equal(eraseQueue.items.length,1,'Invalid hold deletion leaves accepted actions intact');
 eraseReady=true;await eraseQueue.pump();await settle();assert.equal(eraseSent.at(-1),'keep');

 // Session metadata uses the same order as audio, but can run with no device.
 let metadataAudio=false,clearAck;const metadataSent=[];
 const metadataQueue=new Queue({ready:()=>metadataAudio||metadataQueue.items[0]?.metadata===true,notify(){},run:async c=>{metadataSent.push(c);if(c==='clear')await new Promise(r=>clearAck=r);}});
 metadataQueue.enqueue(()=>'offline-name',{track:0,key:'name:0',metadata:true});await settle();
 assert.deepEqual(metadataSent,['offline-name'],'Labels need no audio owner');
 metadataAudio=true;metadataQueue.enqueue(()=>'clear',{track:0,clearTrack:true});
 metadataQueue.enqueue(()=>'old-name',{track:0,key:'name:0',metadata:true});metadataQueue.enqueue(()=>'new-name',{track:0,key:'name:0',metadata:true});
 assert.deepEqual(metadataSent,['offline-name','clear'],'Typing after DEL waits for its acknowledgement');
 clearAck();await settle();assert.deepEqual(metadataSent,['offline-name','clear','new-name'],'Only the newest pending text follows deletion');

 // Naming must stay usable while an unrelated take is being finalized.
 const liveNames=[],liveNameErrors=[];let nameRelease;
 const liveNameQueue=new Queue({ready:()=>true,notify:e=>liveNameErrors.push(e),run:async c=>{liveNames.push(c);if(c==='active')await new Promise(r=>nameRelease=r);}});
 liveNameQueue.enqueue(()=>Queue.wait,{track:1});liveNameQueue.enqueue(()=>'keep-audio',{track:2});
 liveNameQueue.enqueue(()=>'rename-0',{track:0,key:'name:0',metadata:true});await settle();
 assert.deepEqual(liveNames,['rename-0'],'Name edits bypass unrelated finalization waits');
 assert.equal(liveNameQueue.items.length,2,'Naming retains the deferred audio actions');
 liveNameQueue.items[0].resolve=()=>null;await liveNameQueue.pump();await settle();
 assert.deepEqual(liveNames,['rename-0','keep-audio'],'Audio work retains its original relative order');
 liveNameQueue.reset();liveNameQueue.enqueue(()=>'active',{track:1});
 liveNameQueue.enqueue(()=>'rename-0-after',{track:0,key:'name:0',metadata:true});
 liveNameQueue.enqueue(()=>'stale-audio',{track:1});liveNameQueue.enqueue(()=>'panic',{stop:true});
 nameRelease();await settle();assert.deepEqual(liveNames.slice(-3),['active','panic','rename-0-after'],'STOP ALL cancels audio work but preserves pending text');
 // Even a queue filled entirely with metadata must not reject panic or exceed its bound.
 let fullReady=false;const fullNames=[],fullNameErrors=[];
 const fullNameQueue=new Queue({limit:2,ready:()=>fullReady,notify:e=>fullNameErrors.push(e),run:async c=>fullNames.push(c)});
 fullNameQueue.enqueue(()=>'name-0',{track:0,metadata:true});fullNameQueue.enqueue(()=>'name-1',{track:1,metadata:true});
 fullNameQueue.enqueue(()=>'panic',{stop:true});assert.equal(fullNameQueue.items.length,2);
 fullReady=true;await fullNameQueue.pump();await settle();assert.equal(fullNames[0],'panic','Panic always has capacity');
 assert(fullNameErrors.some(e=>e.includes('cancelled')),'Capacity cancellation is explicit');

 // DEL ALL is also an acknowledgement barrier for names typed afterwards.
 let globalNameReady=false;const globalNameSent=[];
 const globalNameQueue=new Queue({ready:()=>globalNameReady,notify(){},run:async c=>globalNameSent.push(c)});
 globalNameQueue.enqueue(()=>'clear-all',{barrier:true});globalNameQueue.enqueue(()=>'name-after-clear-all',{track:0,metadata:true});
 globalNameReady=true;await globalNameQueue.pump();await settle();
 assert.deepEqual(globalNameSent,['clear-all','name-after-clear-all'],'Name priority must not jump a global destructive action');

 // Keep an already-accepted rapid gesture while the worker finalizes PCM.
 let finalizing=true;const deferredSent=[],deferredErrors=[];let deferredTime=0;
 const deferred=new Queue({ready:()=>true,now:()=>deferredTime,notify:e=>deferredErrors.push(e),run:async c=>deferredSent.push(c)});
 deferred.enqueue(()=>finalizing?Queue.wait:'play');deferred.enqueue(()=>'after-play');
 await deferred.pump();assert.deepEqual(deferredSent,[]);assert.equal(deferred.items.length,2,'Finalizing retains original order without spinning');
 finalizing=false;await deferred.pump();await settle();assert.deepEqual(deferredSent,['play','after-play'],'Third tap dispatches after finalization');
 finalizing=true;deferred.enqueue(()=>Queue.wait);deferredTime=4000;await deferred.pump();assert.equal(deferred.items.length,0);assert(deferredErrors.some(e=>e.includes('expired')),'Deferred gestures retain original expiry');
 deferred.enqueue(()=>Queue.wait);deferred.enqueue(()=>'panic',{stop:true});await settle();assert.equal(deferredSent.at(-1),'panic');assert.equal(deferred.items.length,0,'Panic removes deferred gestures');
 // DEL must supersede unsent gestures, including a finalization wait.
 const clearSent=[];const clearQueue=new Queue({ready:()=>true,notify(){},run:async c=>clearSent.push(c)});
 clearQueue.enqueue(()=>Queue.wait,{track:0});clearQueue.enqueue(()=>'stale-record',{track:0});
 clearQueue.enqueue(()=>'clear-0',{track:0,clearTrack:true});await clearQueue.pump();await settle();
 assert.deepEqual(clearSent,['clear-0'],'DEL must cancel its deferred gesture and dispatch immediately');
 let scopedReady=false;const scopedSent=[],scopedErrors=[];
 const scoped=new Queue({ready:()=>scopedReady,notify:e=>scopedErrors.push(e),run:async c=>scopedSent.push(c)});
 scoped.enqueue(()=>Queue.wait,{track:1});scoped.enqueue(()=>'keep-1',{track:1});
 scoped.enqueue(()=>'discard-0',{track:0});scoped.enqueue(()=>'global');
 scoped.enqueue(()=>'clear-0',{track:0,clearTrack:true});scopedReady=true;await scoped.pump();await settle();
 assert.deepEqual(scopedSent,['clear-0'],'Clear bypasses a different track wait');assert.equal(scoped.items.length,3,'Other track/global actions retained');
 scoped.items[0].resolve=()=>null;await scoped.pump();await settle();assert.deepEqual(scopedSent,['clear-0','keep-1','global'],'Unaffected actions retain order');
 scopedReady=false;scoped.enqueue(()=>'panic',{stop:true});scoped.enqueue(()=>'clear-2',{track:2,clearTrack:true});scopedReady=true;await scoped.pump();await settle();
 assert.deepEqual(scopedSent.slice(-2),['panic','clear-2'],'Global panic precedes a track clear');
 scoped.enqueue(()=>'invalid-clear',{clearTrack:true});assert.equal(scopedSent.at(-1),'clear-2');assert(scopedErrors.some(e=>e.includes('valid track')));
 // Already-dispatched work completes; clear then removes later work on that track.
 let finishActive;const activeSent=[];const inFlight=new Queue({ready:()=>true,notify(){},run:async c=>{activeSent.push(c);if(c==='active')await new Promise(r=>finishActive=r);}});
 inFlight.enqueue(()=>'active',{track:0});inFlight.enqueue(()=>'stale',{track:0});inFlight.enqueue(()=>'other',{track:1});inFlight.enqueue(()=>'clear',{track:0,clearTrack:true});
 assert.deepEqual(activeSent,['active']);finishActive();await settle();assert.deepEqual(activeSent,['active','clear','other'],'Clear follows in-flight work without replaying stale actions');

 const gesture=()=>queue.enqueue(()=>state==='empty'?'record':state==='record'?'finish':'play');
 gesture();gesture();gesture();
 assert.deepEqual(sent,['record'],'Only one command can await acknowledgement');
 release();await settle();assert.deepEqual(sent,['record','finish'],'Second press resolves after the acknowledged record');
 release();await settle();assert.deepEqual(sent,['record','finish','play']);
 release();await settle();
 queue.enqueue(()=>'volume-start');
 queue.enqueue(()=>'volume-old',{key:'volume'});queue.enqueue(()=>'volume-new',{key:'volume'});
 release();await settle();assert.equal(sent.at(-1),'volume-new','Sliders retain their last pending value');
 release();await settle();
 queue.enqueue(()=>'in-flight');queue.enqueue(()=>'discard-on-stop');
 queue.enqueue(()=>'stopAll',{stop:true});queue.enqueue(()=>'after-stop');
 release();await settle();assert.equal(sent.at(-1),'stopAll','Stop precedes and removes unsent gestures');
 release();await settle();assert.equal(sent.at(-1),'after-stop');release();await settle();
 ready=false;queue.enqueue(()=>'stale');clock=4000;queue.pump();assert(!sent.includes('stale'));
 queue.enqueue(()=>'stopAll',{stop:true});clock=10000;ready=true;queue.pump();
 assert.equal(sent.at(-1),'stopAll','Urgent stop survives a pause beyond normal command expiry');release();await settle();
 ready=false;queue.enqueue(()=>'expired');clock+=4000;ready=true;queue.pump();await settle();
 assert(!sent.includes('expired'));assert(errors.some(e=>e.includes('expired')));
 ready=false;queue.enqueue(()=>'wrong-generation');queue.reset();ready=true;queue.pump();await settle();
 assert(!sent.includes('wrong-generation'));
 ready=false;for(let i=0;i<129;++i)queue.enqueue(()=>i);
 assert.equal(queue.items.length,128);assert(errors.some(e=>e.includes('Too many')));
 queue.close();ready=true;queue.pump();await settle();assert.equal(queue.items.length,0);
 // Rejected commands must not deadlock subsequent input.
 const recovered=[];const retry=new Queue({ready:()=>true,notify:e=>errors.push(e),run:async c=>{if(c==='fail')throw Error('rejected');recovered.push(c);}});
 retry.enqueue(()=>'fail');retry.enqueue(()=>'recovered');await settle();assert.deepEqual(recovered,['recovered']);
 console.log('PASS: rapid gestures ordered by acknowledged state, slider coalescing, priority Stop, pause/resume, expiry, generation reset, bounded queue, close and rejection recovery');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Reuse the exact original reverse checkbox markup with native requested state.
snapshot.tracks[0].reverse=true;cards=context.window.AionLoopMarkup(snapshot,'normal');
assert(/type="checkbox" checked id="loop-0-reverse"/.test(cards[0]));
snapshot.tracks[0].reverse=false;cards=context.window.AionLoopMarkup(snapshot,'normal');
assert(/type="checkbox"  id="loop-0-reverse"/.test(cards[0]));

keyboard.down(key('KeyZ','z',{ctrlKey:true,target:{tagName:'BUTTON'}}));
keyboard.down(key('KeyZ','z',{metaKey:true,shiftKey:true,target:{tagName:'INPUT',type:'range'}}));
assert.deepEqual(events.splice(0),[['history',false],['history',true]]);
snapshot.tracks[0].undoCount=2;snapshot.tracks[0].redoCount=1;cards=context.window.AionLoopMarkup(snapshot,'normal');
assert(/title="Undo Overdub" >UNDO/.test(cards[0])&&/title="Redo Overdub" >REDO/.test(cards[0]),'Original history buttons reflect native counts');

{
 const reference=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8');
 const a=reference.indexOf('                // Draw Waveform',reference.indexOf('static updateLivePerformanceState'));
 const b=reference.indexOf(' else if ((loop.state',a);assert(a>=0&&b>a);
 const original=reference.slice(a,b);
 const renderer=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8').split('window.AionDrawWaveform=')[1];assert(renderer);
 for(const dpr of [1,1.25,2,4])for(const w of [1,180,720,1200])for(const state of ['empty','playing','stopped','queued','stopping','overdubbing','multiplying'])for(const progress of [0,0.333,1]){
  const run=native=>{const ops=[],ctx={};for(const key of ['resetTransform','scale','clearRect','fillRect'])ctx[key]=(...v)=>ops.push([key,...v,ctx.fillStyle,ctx.globalAlpha]);
   const cvs={clientWidth:w,clientHeight:30,width:300,height:40,getContext:()=>ctx},loop={state,wavePeaks:Array.from({length:720},(_,i)=>Math.abs(Math.sin(i*0.19))*0.8)};
   const context={window:{devicePixelRatio:dpr},cvs,loop,progress};vm.createContext(context);
   if(native)vm.runInContext('const draw='+renderer+';draw(cvs,loop,progress);',context);
   else vm.runInContext(`const dpr=window.devicePixelRatio,w=cvs.clientWidth,h=cvs.clientHeight,playheadX=Math.floor(progress*w),ctx=cvs.getContext('2d');cvs.width=Math.round(w*dpr);cvs.height=Math.round(h*dpr);ctx.resetTransform();ctx.scale(dpr,dpr);ctx.clearRect(0,0,w,h);${original};if(loop.state!=='empty'){ctx.fillStyle='#fff';ctx.fillRect(playheadX,0,1,h);}`,context);
   return {ops,width:cvs.width,height:cvs.height};};
  assert.deepEqual(run(true),run(false),'Original waveform canvas parity');
 }
 console.log('PASS: original waveform colors, dim/bright bars, white playhead and HiDPI canvas operations');
}

{
 const reference=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8'),a=reference.indexOf('                // Draw Waveform',reference.indexOf('static updateLivePerformanceState')),b=reference.indexOf('            // Draw Playhead',a);
 const original=reference.slice(a,b),renderer=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8').split('window.AionDrawWaveform=')[1];
 for(const dpr of [1,1.25,2,4])for(const width of [1,180,720,1200])for(const mode of ['off','dynamic'])for(const captureState of ['recording','overdubbing','substituting','multiplying'])for(const now of [0.25,2.5,50]){
  const run=native=>{const ops=[],ctx={};for(const name of ['resetTransform','scale','clearRect','fillRect','beginPath','moveTo','lineTo','stroke','fillText'])ctx[name]=(...args)=>ops.push([name,...args,ctx.fillStyle,ctx.globalAlpha,ctx.strokeStyle,ctx.lineWidth,ctx.font]);
   const cvs={clientWidth:width,clientHeight:30,width:300,height:40,getContext:()=>ctx},loop={state:captureState,wavePeaks:null,graph:{startTime:0.25}},progress=0.333,live={samples:Array.from(Float32Array.from({length:512},(_,i)=>0.5*Math.sin(i*0.31))),syncMode:mode,now,barDuration:60/137.3*7};
   const context={window:{devicePixelRatio:dpr},cvs,loop,progress,live};vm.createContext(context);
   if(native)vm.runInContext('const draw='+renderer+';draw(cvs,loop,progress,live);',context);
   else vm.runInContext(`const dpr=window.devicePixelRatio,w=cvs.clientWidth,h=cvs.clientHeight,playheadX=Math.floor(progress*w),ctx=cvs.getContext('2d'),state={syncMode:live.syncMode,liveRecordAnalyser:{getFloatTimeDomainData:out=>out.set(live.samples)},liveRecordAnalyserData:new Float32Array(512)},now=live.now,SyncManager={getBarDuration:()=>live.barDuration};cvs.width=Math.round(w*dpr);cvs.height=Math.round(h*dpr);ctx.resetTransform();ctx.scale(dpr,dpr);ctx.clearRect(0,0,w,h);${original};if(loop.state!=='empty'){ctx.fillStyle='#fff';ctx.fillRect(playheadX,0,1,h);}`,context);
   return {ops,width:cvs.width,height:cvs.height};};
  assert.deepEqual(run(true),run(false),'Original live trace and dynamic bar markers');
 }
 console.log('PASS: original live trace fills/line/colors, rolling four-bar markers and HiDPI operations');
}

// Stationary rows may skip AionDrawWaveform only when every observable input is
// unchanged. Active/live frames always draw, and each recovery input invalidates
// the plan: canvas identity/backing, generation, state, waveform id, progress, peaks, DPR and
// logical size. Count the caller's simulated draws before/after the guard.
{
 const source=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8');
 const from=source.indexOf('window.AionWaveformRepaintPlan='),to=source.indexOf('// Original committed-waveform renderer',from);
 assert(from>=0&&to>from,'Locate the stationary waveform repaint plan');
 const load=dpr=>{const context={window:{devicePixelRatio:dpr}};return {window:context.window,plan:vm.runInNewContext(source.slice(from,to)+'\nwindow.AionWaveformRepaintPlan',context)};};
 const peaks=Array.from({length:720},(_,i)=>Math.abs(Math.sin(i*0.19))*0.8);
 for(const state of ['empty','stopped']){
  const {window,plan}=load(1),cvs={clientWidth:126,clientHeight:26,width:126,height:26};
  const loop={state,waveformId:state==='stopped'?1:0,wavePeaks:state==='stopped'?peaks:null};
  let cache,draws=0;
  for(let n=0;n<10;++n){const next=plan(cvs,loop,0.5,null,7,cache);if(next!==cache||next===null){cache=next;++draws;}}
  assert.equal(draws,1,state+' repeated snapshot draws once, not every refresh');
  assert.equal(plan(cvs,loop,0.5,null,7,cache),cache,state+' unchanged plan is reusable');
  const invalid=[];
  const check=(label,next)=>{if(next===cache||next===null)invalid.push(label);};
  check('progress',plan(cvs,loop,0.75,null,7,cache));
  check('generation',plan(cvs,loop,0.5,null,8,cache));
  check('waveformId',plan(cvs,{...loop,waveformId:2},0.5,null,7,cache));
  check('canvas',plan({...cvs},loop,0.5,null,7,cache));
  cvs.width=99;check('backing',plan(cvs,loop,0.5,null,7,cache));cvs.width=126;
  cvs.clientWidth=180;check('width',plan(cvs,loop,0.5,null,7,cache));cvs.clientWidth=126;
  cvs.clientHeight=40;check('height',plan(cvs,loop,0.5,null,7,cache));cvs.clientHeight=26;
  window.devicePixelRatio=2;check('dpr',plan(cvs,loop,0.5,null,7,cache));window.devicePixelRatio=1;
  if(state==='stopped'){
   check('peaks replacement',plan(cvs,{...loop,wavePeaks:peaks.slice()},0.5,null,7,cache));
   check('peaks availability',plan(cvs,{...loop,wavePeaks:null},0.5,null,7,cache));
  }
  assert.deepEqual(invalid,[],state+' recovery inputs must repaint');
  assert.equal(plan(cvs,{...loop,state:'playing'},0.5,null,7,cache),null,'active row always draws');
  assert.equal(plan(cvs,{...loop,state:'recording'},0.5,{samples:[]},7,cache),null,'live row always draws');
  let transitionCache=null,transitionDraws=0;
  for(const nextState of ['playing','stopped','stopped','stopped']){const next=plan(cvs,{...loop,state:nextState},0.5,null,7,transitionCache);if(next!==transitionCache||next===null){transitionCache=next;++transitionDraws;}}
  assert.equal(transitionDraws,2,'stop transition draws once, then repeated stopped snapshots are skipped');
 }
 // Logical CSS dimensions differ from backing dimensions on HiDPI displays.
 // Repeated stationary frames must remain cacheable there too.
 for(const dpr of [1.25,1.5,2,3]){
  const {plan}=load(dpr),cvs={clientWidth:126,clientHeight:26,width:Math.round(126*dpr),height:Math.round(26*dpr)};
  for(const state of ['empty','stopped']){
   const loop={state,waveformId:state==='stopped'?1:0,wavePeaks:state==='stopped'?peaks:null};
   const first=plan(cvs,loop,0,null,7,null);
   assert.equal(plan(cvs,loop,0,null,7,first),first,`stationary ${state} reuses plan at DPR ${dpr}`);
  }
 }
 console.log('PASS: stationary empty/stopped repaint guard skips 9 of 10 unchanged draws while canvas, DPR, generation, state, waveform id, progress, peaks and backing recovery invalidate it');
}

{
 const reference=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8'),a=reference.indexOf('    getProgress(now) {',reference.indexOf('class Loop {')),method=reference.slice(a,reference.indexOf('\n    }',a)+6);assert(a>=0);
 const product=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').split('\n').find(line=>line.includes('const progress=recording?'));assert(product);
 for(const rate of [8000,48000,96000])for(const mode of [0,1,2])for(const elapsed of [1/rate,0.3,2.75,12]){
  const snapshot={frame:Math.round((0.137+elapsed)*rate),sampleRate:rate,syncMode:mode,gridLength:60/137.3*7},t={state:'recording',captureStartFrame:Math.round(0.137*rate)};t.graph={startTime:t.captureStartFrame/rate};
  const native={snapshot,t,recording:true};vm.createContext(native);vm.runInContext(product+';globalThis.result=progress;',native);
  const original={snapshot,t,state:{syncEnabled:mode!==0},SyncManager:{getLoopLength:()=>snapshot.gridLength}};vm.createContext(original);vm.runInContext(`class Original{${method}}globalThis.result=Original.prototype.getProgress.call(t,snapshot.frame/snapshot.sampleRate);`,original);
  assert(Math.abs(native.result-original.result)<=1e-12,'Recording playhead follows unchanged getProgress after mode changes');
 }
 console.log('PASS: original DYNAMIC recording playhead, including sync-mode changes during capture');
}

// A queued STUT start must be invalid after release/cancel, even without audio ack.
{const sandbox={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),sandbox);
 let start=[],stop=[];const hold=new sandbox.window.AionStutter({start:(id,valid)=>start.push({id,valid}),stop:id=>stop.push(id)});
 hold.press(0,'p1');hold.press(0,'p1');hold.press(0,'p2');assert.equal(start.length,1);assert(start[0].valid());
 hold.release('p1');assert(!start[0].valid());assert.deepEqual(stop,[0]);hold.release('p1');assert.equal(stop.length,1);
 hold.press(0,'p1');hold.press(1,'p2');hold.cancelTrack(0);assert(!start[1].valid());assert(start[2].valid());hold.cancel();assert(!start[2].valid());assert.equal(hold.presses.size,0);
 console.log('PASS: STUT momentary ownership, repeated/multi-pointer guards, queued cancellation, per-track/global cleanup');}

// STUT audio cursor may repeat; the original waveform playhead follows graph/master time.
{const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').split('\n').find(line=>line.includes('const progress=recording?'));assert(code);
 for(const progress of [0,0.123,0.5,0.999])for(const stuttering of [false,true]){const native={snapshot:{},t:{length:4096,position:17,stuttering,stutterClock:true,clockProgress:progress},recording:false};vm.createContext(native);vm.runInContext(code+';globalThis.result=progress;',native);assert.equal(native.result,progress,'Held/released STUT routes original clock to unchanged canvas');}
 console.log('PASS: original STUT waveform clock remains independent of fragment cursor after release');}

// Export must follow an acknowledged edit/finalization, retain its click-time
// name and remain owned by its track's pending-clear barrier.
(async()=>{
 const native={window:{},snapshot:{generation:1,tracks:[{state:'playing',length:512,waveformId:1}]},rows:[{name:{value:'Before'}}],enabled:()=>true,Date:{now:()=>123}};vm.createContext(native);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 let ready=true,finish;const calls=[];
 native.scheduler=new native.window.AionCommandQueue({ready:()=>ready,notify:message=>assert.fail(message),run:async c=>{calls.push(c);if(c.action==='normalize'){native.snapshot.tracks[0].state='finalizing';await new Promise(r=>finish=r);}if(c.action==='clear')Object.assign(native.snapshot.tracks[0],{state:'empty',length:0,waveformId:0});}});
 const controller=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8'),method=/const exportLoop=\(track,format='pcm16'\)=>\{[\s\S]*?\n        \};/.exec(controller);assert(method);vm.runInContext(method[0]+'globalThis.exportLoop=exportLoop;',native);
 native.scheduler.enqueue(()=>({action:'normalize',track:0}),{track:0});native.exportLoop(0);native.rows[0].name.value='Later';
 assert.equal(calls.length,1);finish();await new Promise(setImmediate);assert.equal(calls.length,1,'Export waits for worker finalization after the edit acknowledgement');
 Object.assign(native.snapshot.tracks[0],{state:'playing',waveformId:2});await native.scheduler.pump();assert.equal(calls.length,2);assert.equal(calls[1].action,'exportLoop');assert.equal(calls[1].waveformId,2,'Export latest committed edited clip');assert.equal(calls[1].filename,'Before_123.wav','Filename belongs to the click, not later typing');assert.equal(calls[1].format,undefined,'Ordinary waveform click stays PCM16');
  native.exportLoop(0,'float32');await native.scheduler.pump();assert.equal(calls.length,3);assert.equal(calls[2].format,'float32','Shift waveform click requests float32');
 ready=false;native.exportLoop(0);assert.equal(native.scheduler.items[0].track,0);native.scheduler.enqueue(()=>({action:'clear',track:0}),{track:0,clearTrack:true});ready=true;await native.scheduler.pump();assert.equal(calls.filter(c=>c.action==='exportLoop').length,2,'DEL supersedes an unsent export');
 native.exportLoop(0);assert.equal(native.scheduler.items.length,0,'Empty waveform is a no-op');
 console.log('PASS: export gesture FIFO, finalization wait, latest clip identity, click-time filename and DEL/empty cancellation');
})().catch(e=>{console.error(e);process.exitCode=1;});

{
 const sandbox={window:{}};vm.createContext(sandbox);vm.runInContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),sandbox);
 const target=sandbox.window.AionMidiSliderTarget;
 for(let i=0;i<20;++i){assert.equal(target(`loop-vol-slider-${i}`),33+i);assert.equal(target(`loop-pan-slider-${i}`),53+i);}
 for(const id of ['loop-vol-slider-20','loop-vol-slider--1','loop-fbk-slider-0','loop-speed-slider-0','master','map-midi-0','loop-pan-slider-0-extra'])assert.equal(target(id),-1,'Unported/non-slider targets never start continuous learn');
 const reference=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8'),a=reference.indexOf('    static setupTouchSafety()'),b=reference.indexOf('\n    }',a)+6;assert(a>=0&&b>a);
 let handler;const state={};const oracle={state,document:{addEventListener:(type,fn)=>{if(type==='contextmenu')handler=fn;}},KeyMapManager:{setStatus(){}},setTimeout:()=>1,clearTimeout(){}};
 vm.runInNewContext(`class App{${reference.slice(a,b)}}App.setupTouchSafety();`,oracle);
 for(let i=0;i<20;++i){const slider={tagName:'INPUT',type:'range',min:'0',max:'2',style:{},matches:()=>false,getAttribute:()=>`UIManager.setLoopVolume(${i}, this.value);`};handler({target:slider,preventDefault(){}});assert.equal(state.midiLearn.type,'loop_vol');assert.equal(target(`live_mm_slider_l_${i}`),33+state.midiLearn.id,'Original LIVE oninput maps to the same native volume target');}
 for(const id of ['live_mm_slider_l_20','live_mm_slider_l_-1','live_mm_slider_l_0_extra','live_mm_slider_master_vol','live_mm_slider_in_0','live_mm_slider_d_0','live_mm_slider_s_0'])assert.equal(target(id),-1,'Only ported LIVE loop volume aliases may learn');
 console.log('PASS: original volume/pan and 20 original LIVE slider learn gestures share existing targets; unsupported controls excluded');
}

{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),listener=source.split(/\r?\n/).find(l=>l.includes("button.disabled=false;button.addEventListener('click'"));assert(listener);
 for(const initial of [false,true]){
  const native={enabled:initial};let press;
  const context={current:{enabled:initial},button:{addEventListener:(event,callback)=>{assert.equal(event,'click');press=callback;}},send:async request=>{if(request.action==='enable')native.enabled=request.enabled;else if(request.action==='toggle')native.enabled=!native.enabled;else assert.fail('Unexpected MIDI enable action');return{ok:true};},listDevices:()=>{},notify:message=>assert.fail(message)};
  vm.runInNewContext(listener,context);press();press();assert.equal(native.enabled,initial,'Two rapid clicks before a new snapshot must preserve MIDI enable state');press();assert.equal(native.enabled,!initial,'Third rapid click must toggle once');
 }
 console.log('PASS: rapid MIDI enable/disable clicks before snapshot updates preserve every gesture');
}

{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),listener=source.split(/\r?\n/).find(l=>l.includes("document.addEventListener('keydown'"));assert(listener);
 for(const current of [undefined,{learnTarget:-1},{learnTarget:33}]){
  let nativeLearn=33,keyDown;
  const context={current,document:{addEventListener:(event,callback)=>{assert.equal(event,'keydown');keyDown=callback;}},send:async request=>{assert.equal(request.action,'cancelLearn');nativeLearn=-1;return{ok:true};},notify:message=>assert.fail(message)};
  vm.runInNewContext(listener,context);keyDown({code:'Escape',preventDefault(){}});assert.equal(nativeLearn,-1,'Escape must cancel accepted learning even before its snapshot arrives');
  nativeLearn=33;keyDown({code:'KeyA',preventDefault(){assert.fail('Ordinary keys must be unaffected');}});assert.equal(nativeLearn,33);
 }
 console.log('PASS: Escape cancellation before first/updated MIDI snapshot, with unrelated keys preserved');
}

{
 const midiSource=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const docLine=midiSource.split(/\r?\n/).find(l=>l.includes("document.addEventListener('keydown'")),nameLine=looper.split(/\r?\n/).find(l=>l.includes("name.addEventListener('keydown'"));assert(docLine&&nameLine);
 let docHandler,nameHandler,capture=false,nativeLearn=33,stopped=false;
 const context={current:{learnTarget:33},document:{addEventListener:(type,handler,options)=>{docHandler=handler;capture=options===true||options?.capture===true;}},name:{addEventListener:(type,handler)=>{nameHandler=handler;},blur(){}},send:async()=>{nativeLearn=-1;return{ok:true};},notify:message=>assert.fail(message)};
 vm.runInNewContext(docLine+'\n'+nameLine,context);
 const event={code:'Escape',key:'Escape',preventDefault(){},stopPropagation(){stopped=true;}};
 if(capture)docHandler(event);nameHandler(event);if(!stopped)docHandler(event);
 assert.equal(nativeLearn,-1,'Escape must cancel MIDI learn even when the original native name field stops key bubbling');
 console.log('PASS: MIDI Escape survives focused loop-name keyboard isolation');
}

(async()=>{
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),native);
 const requests=[],waiting=[],errors=[];let focused=null,helper;
 const element=id=>({blurs:0,blur(){++this.blurs;focused=null;helper.blur(id,this);}}),a=element(0),b=element(1);
 helper=new native.window.AionMidiFieldLearn({active:()=>focused,notify:message=>errors.push(message),send:request=>{requests.push(request);return request.action==='learn'?new Promise((resolve,reject)=>waiting.push({resolve,reject})):Promise.resolve({ok:true});}});
 focused=a;helper.focus(0,a);helper.render({revision:0,learnTarget:-1});assert.equal(a.blurs,0,'Pre-learn snapshot cannot blur field');helper.blur(0,a);focused=b;helper.focus(1,b);
 waiting[0].resolve({revision:4});await Promise.resolve();helper.render({revision:99,learnTarget:-1});assert.equal(b.blurs,0,'Old focus reply cannot complete newer field');
 waiting[1].resolve({revision:5});await Promise.resolve();helper.render({revision:4,learnTarget:-1});assert.equal(b.blurs,0,'Old snapshot cannot complete accepted field');helper.render({revision:5,learnTarget:1});assert.equal(b.blurs,0);helper.render({revision:6,learnTarget:-1});assert.equal(b.blurs,1,'Accepted completion releases focus');assert.equal(requests.filter(r=>r.action==='cancelLearn').length,1,'Completion blur cannot issue another cancellation');assert.equal(requests[1].target,0,'Explicit blur cancellation is target scoped');
 focused=a;helper.focus(0,a);waiting[2].reject(Error('queue full'));await Promise.resolve();await Promise.resolve();assert.equal(a.blurs,1,'Failed learn releases focus for retry');assert.deepEqual(errors,['queue full']);
 focused=a;helper.focus(0,a);waiting[3].resolve({revision:8});await Promise.resolve();helper.render({revision:9,learnTarget:33});assert.equal(a.blurs,2,'New slider learn releases old field without cancelling slider');assert.equal(requests.filter(r=>r.action==='cancelLearn').length,1);
 console.log('PASS: MIDI mapping focus/blur ownership, delayed replies/snapshots, completion blur, failed retry and slider handoff');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Compare default X routing with the unchanged original keyboard dispatcher.
{
 const original=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const start=original.indexOf('static handleKeyboardPress('),end=original.indexOf('\n    }',start)+6;assert(start>=0);
 let expected=0,actual=0;
 const oracle={document:{getElementById:()=>null},SAMPLER_HOTKEYS:[],state:{listeningForInput:{active:false},keyMapping:{kbd:new Array(33).fill(null)},midiLearn:{active:false}},LoopManager:{clearAll(){++expected;}}};
 vm.createContext(oracle);vm.runInContext(`class App{${original.slice(start,end)}};globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const keyboard=new native.window.AionPerformance({track:()=>null,clearAll(){++actual;}});
 const targets=[{tagName:'BODY'},{tagName:'INPUT',type:'text'},{tagName:'TEXTAREA'},{tagName:'SELECT'},...['range','checkbox','radio','button','file','submit','reset','number'].map(type=>({tagName:'INPUT',type}))];
 for(const target of targets)for(const flags of [{},{shiftKey:true},{repeat:true},{ctrlKey:true},{metaKey:true},{altKey:true}]){
  let originalPrevented=0,nativePrevented=0;expected=actual=0;
  const event={code:'KeyX',key:flags.shiftKey?'X':'x',target,...flags};
  oracle.dispatch({...event,preventDefault(){++originalPrevented;}});
  keyboard.down({...event,preventDefault(){++nativePrevented;}});
  assert.equal(actual,expected,'Original X dispatch '+JSON.stringify(event));assert.equal(nativePrevented,originalPrevented,'Original X preventDefault');
 }
 for(const event of [{code:'KeyC',key:'x'},{code:'KeyX',key:'x',target:{tagName:'DIV',isContentEditable:true}}]){
  actual=0;keyboard.down({target:{tagName:'BODY'},preventDefault(){},...event});assert.equal(actual,0,'Physical-key routing and native editable-content guard');
 }
 console.log('PASS: original X/Shift-X/repeat shortcut, physical key, modifiers and text/range/control guards');
}

// STOP ALL, like DEL ALL, precedes the original generic repeat guard.
{
 const original=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const start=original.indexOf('static handleKeyboardPress('),end=original.indexOf('\n    }',start)+6;assert(start>=0);
 let expected=0,actual=0,cases=0;
 const oracle={document:{getElementById:()=>null},SAMPLER_HOTKEYS:[],state:{listeningForInput:{active:false},keyMapping:{kbd:new Array(33).fill(null)},midiLearn:{active:false}},LoopManager:{stopAll(){++expected;}}};
 vm.createContext(oracle);vm.runInContext(`class App{${original.slice(start,end)}};globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const keyboard=new native.window.AionPerformance({track:()=>null,stop(){++actual;}});
 const targets=[{tagName:'BODY'},{tagName:'BUTTON'},{tagName:'INPUT',type:'text'},{tagName:'TEXTAREA'},{tagName:'SELECT'},...['range','checkbox','radio','button','file','submit','reset','number'].map(type=>({tagName:'INPUT',type}))];
 for(const target of targets)for(const repeat of [false,true])for(const flags of [{},{shiftKey:true},{ctrlKey:true},{metaKey:true},{altKey:true}]){
  let originalPrevented=0,nativePrevented=0;expected=actual=0;
  const event={code:'Space',key:' ',target,repeat,...flags};
  oracle.dispatch({...event,preventDefault(){++originalPrevented;}});
  keyboard.down({...event,preventDefault(){++nativePrevented;}});
  assert.equal(actual,expected,'Original Space dispatch '+JSON.stringify(event));assert.equal(nativePrevented,originalPrevented,'Original Space preventDefault');++cases;
 }
 for(const event of [{code:'KeyC',key:' '},{code:'Space',key:' ',target:{tagName:'DIV',isContentEditable:true}}]){
  actual=0;keyboard.down({target:{tagName:'BODY'},preventDefault(){},...event});assert.equal(actual,0,'Physical Space and native editable-content guard');
 }
 assert.equal(keyboard.presses.size,0,'STOP ALL never creates loop hold timers');
 console.log(`PASS: ${cases} unchanged original Space/repeat/Shift/modifier/text/control routing cases`);
}

// Original global RTRG shortcuts run before the generic loop-repeat guard.
{
 const original=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const start=original.indexOf('static handleKeyboardPress('),end=original.indexOf('\n    }',start)+6;assert(start>=0);
 let expected=0,actual=0,cases=0;
 const oracle={document:{getElementById:()=>null},SAMPLER_HOTKEYS:[],state:{listeningForInput:{active:false},keyMapping:{kbd:new Array(33).fill(null)},midiLearn:{active:false},loops:Array.from({length:20},()=>({retrigger(){++expected;}}))},EffectManager:{activeTab:0}};
 vm.createContext(oracle);vm.runInContext(`class App{${original.slice(start,end)}};globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const timers=new Map();let timer=0;
 const keyboard=new native.window.AionPerformance({track:()=>null,retrigger(){++actual;}},{set:fn=>{timers.set(++timer,fn);return timer;},clear:id=>timers.delete(id)});
 const targets=[{tagName:'BODY'},{tagName:'BUTTON'},{tagName:'INPUT',type:'text'},{tagName:'TEXTAREA'},{tagName:'SELECT'},...['range','checkbox','radio','button','file','submit','reset','number'].map(type=>({tagName:'INPUT',type}))];
 for(const tab of [0,19])for(const target of targets)for(const repeat of [false,true])for(const flags of [{},{shiftKey:true},{ctrlKey:true},{metaKey:true},{altKey:true}])for(const shortcut of [{code:'Slash',key:'/'},{code:'NumpadDivide',key:'/'},{code:'NumpadDivide',key:'Unidentified'},{code:'KeyA',key:'/'},{code:'Slash',key:'?'}]){
  oracle.EffectManager.activeTab=tab;expected=actual=0;let originalPrevented=0,nativePrevented=0;
  const event={target,repeat,...shortcut,...flags};oracle.dispatch({...event,preventDefault(){++originalPrevented;}});keyboard.down({...event,preventDefault(){++nativePrevented;}});
  assert.equal(actual,expected,'Original RTRG shortcut '+JSON.stringify(event));assert.equal(nativePrevented,originalPrevented,'Original RTRG preventDefault');++cases;
 }
 keyboard.down({code:'Slash',key:'/',repeat:true,target:{tagName:'DIV',isContentEditable:true},preventDefault(){throw Error('Editable text must pass through');}});
 assert.equal(timers.size,0);assert.equal(keyboard.presses.size,0,'RTRG repeats never create held cut/delete ownership');
 console.log(`PASS: ${cases} unchanged original RTRG shortcut/repeat/Shift/modifier/character/text/control routing cases`);
}

// Original global MULT shortcuts run before the generic loop-repeat guard.
{
 const original=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const start=original.indexOf('static handleKeyboardPress('),end=original.indexOf('\n    }',start)+6;assert(start>=0);
 let expected=0,actual=0,cases=0;
 const oracle={document:{getElementById:()=>null},SAMPLER_HOTKEYS:[],state:{listeningForInput:{active:false},keyMapping:{kbd:new Array(33).fill(null)},midiLearn:{active:false},loops:Array.from({length:20},()=>({multiply(){++expected;}}))},EffectManager:{activeTab:0}};
 vm.createContext(oracle);vm.runInContext(`class App{${original.slice(start,end)}};globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const timers=new Map();let timer=0;
 const keyboard=new native.window.AionPerformance({track:()=>null,multiply(){++actual;}},{set:fn=>{timers.set(++timer,fn);return timer;},clear:id=>timers.delete(id)});
 const targets=[{tagName:'BODY'},{tagName:'BUTTON'},{tagName:'INPUT',type:'text'},{tagName:'TEXTAREA'},{tagName:'SELECT'},...['range','checkbox','radio','button','file','submit','reset','number'].map(type=>({tagName:'INPUT',type}))];
 for(const tab of [0,19])for(const target of targets)for(const repeat of [false,true])for(const flags of [{},{shiftKey:true},{ctrlKey:true},{metaKey:true},{altKey:true}])for(const shortcut of [{code:'Backslash',key:'\\'},{code:'IntlBackslash',key:'\\'},{code:'KeyA',key:'\\'},{code:'Backslash',key:'|'}]){
  oracle.EffectManager.activeTab=tab;expected=actual=0;let originalPrevented=0,nativePrevented=0;
  const event={target,repeat,...shortcut,...flags};oracle.dispatch({...event,preventDefault(){++originalPrevented;}});keyboard.down({...event,preventDefault(){++nativePrevented;}});
  assert.equal(actual,expected,'Original MULT shortcut '+JSON.stringify(event));assert.equal(nativePrevented,originalPrevented,'Original MULT preventDefault');++cases;
 }
 keyboard.down({code:'Backslash',key:'\\',repeat:true,target:{tagName:'DIV',isContentEditable:true},preventDefault(){throw Error('Editable text must pass through');}});
 assert.equal(timers.size,0);assert.equal(keyboard.presses.size,0,'MULT repeats never create held cut/delete ownership');
 console.log(`PASS: ${cases} unchanged original MULT shortcut/repeat/Shift/modifier/character/text/control routing cases`);
}

// A fresh keyboard press recovers the original lost-release entry only after >10s.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const method=name=>{const start=source.indexOf('static '+name+'('),end=source.indexOf('\n    }',start)+6;assert(start>=0);return source.slice(start,end);};
 // Globals are unmapped only to isolate every original Shift+Digit loop path; SUS/keymap migration is separate.
 for(const shift of [false,true])for(const digit of '1234567890'){
  let clock=1000,expected=0,actual=0,timer=0;const originalTimers=new Map();
  const oracle={window:{},SAMPLER_HOTKEYS:[],Date:{now:()=>clock},setTimeout:fn=>(originalTimers.set(++timer,fn),timer),clearTimeout:id=>originalTimers.delete(id),document:{getElementById:()=>null},LoopManager:{handleAction(){++expected;}},state:{listeningForInput:{active:false},midiLearn:{active:false},keyMapping:{kbd:Array.from('1234567890').concat(new Array(23).fill(null))},inputPressTimers:{},globalSusMode:false,loops:Array.from({length:20},()=>({state:'recording'}))}};
  vm.createContext(oracle);vm.runInContext(`class App{${method('handleKeyboardPress')}${method('handleInputPress')}${method('keyboardPressId')}};globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
  const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
  const keyboard=new native.window.AionPerformance({track:()=>({state:'recording'}),action(){++actual;},hold(){}},{now:()=>clock,set:()=>++timer,clear(){}});
  const event={code:'Digit'+digit,key:shift?')!@#$%^&*('[Number(digit)]:digit,shiftKey:shift,target:{tagName:'BODY'},preventDefault(){}};
  for(const elapsed of [0,9999,10000,10001,10002,20001,20002]){clock=1000+elapsed;oracle.dispatch(event);keyboard.down(event);assert.equal(actual,expected,'Original keyboard lost-release boundary '+JSON.stringify({shift,digit,elapsed}));}
  const before=actual;clock+=10001;keyboard.down({...event,repeat:true});keyboard.down({...event,ctrlKey:true});keyboard.down({...event,target:{tagName:'INPUT',type:'text'}});assert.equal(actual,before,'Repeat/modifier/text events cannot recover or refresh a held key');
  oracle.dispatch(event);keyboard.down(event);assert.equal(actual,expected,'Ignored packets cannot postpone fresh-press recovery');keyboard.cancel();
 }
 {
  let clock=0,timer=0,actions=0,erased=0;const timers=new Map(),holds=[];const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
  const keyboard=new native.window.AionPerformance({track:()=>({state:'playing'}),action(){++actions;},hold:(id,state,valid)=>holds.push(valid),erase(){++erased;}},{now:()=>clock,set:fn=>(timers.set(++timer,fn),timer),clear:id=>timers.delete(id)});
  keyboard.press(0,'Digit1');const old=[...timers.values()];old[0]();keyboard.press(1,'Digit2');
  clock=10001;assert.equal(actions,2,'Age alone never expires a held press');keyboard.press(0,'Digit1');assert.equal(actions,3,'Fresh press recovers even with monotonic origin zero');assert(!holds[0](),'Queued old cut is invalid after recovery');
  for(const callback of old)callback();assert.equal(erased,0,'Old deferred hold/delete callbacks cannot act on replacement press');assert(keyboard.presses.get('Digit2').valid(),'Recovery is scoped to its key');assert.equal(timers.size,4,'Only recovered key timers are replaced');keyboard.cancel();assert.equal(timers.size,0);
 }
 console.log('PASS: unchanged original fresh-key >10s recovery for all 20 loops, exact boundary/no age refresh, ignored repeats/focus, scoped timer/queued-action cancellation');
}

// The original maps keypad characters; NumLock navigation is not a loop press.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const method=name=>{const start=source.indexOf('static '+name+'('),end=source.indexOf('\n    }',start)+6;assert(start>=0);return source.slice(start,end);};
 let expected=[],actual=[],timer=0;const timers=new Map();
 const oracle={window:{},SAMPLER_HOTKEYS:[],document:{getElementById:()=>null},state:{listeningForInput:{active:false},midiLearn:{active:false},keyMapping:{kbd:Array.from('1234567890').concat(new Array(20).fill(null),['+','-','*'])},loops:Array.from({length:20},()=>({}))}};
 vm.createContext(oracle);oracle.record=id=>expected.push(id);
 vm.runInContext(`class App{${method('handleKeyboardPress')}${method('keyboardPressId')}static handleInputPress(id){record(id);}};globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const keyboard=new native.window.AionPerformance({track:()=>({state:'recording'}),action:id=>actual.push(id),hold(){}},{now:()=>1000,set:fn=>(timers.set(++timer,fn),timer),clear:id=>timers.delete(id)});
 const navigation=['Insert','End','ArrowDown','PageDown','ArrowLeft','Clear','ArrowRight','Home','ArrowUp','PageUp'];
 for(const digit of '0123456789')for(const shiftKey of [false,true])for(const key of [digit,navigation[Number(digit)],'Unidentified','']){
  const event={code:'Numpad'+digit,key,shiftKey,target:{tagName:'BODY'},preventDefault(){}};expected=[];actual=[];
  oracle.dispatch(event);keyboard.down(event);assert.deepEqual(actual,expected,'Original keypad digit/navigation routing '+JSON.stringify({digit,key,shiftKey}));
  keyboard.up({...event,key:navigation[Number(digit)],shiftKey:!shiftKey});assert.equal(keyboard.presses.size,0,'Release follows physical keypad key even if NumLock/Shift changed');assert.equal(timers.size,0);
 }
 // Dispatch uses the reported digit, not the number in its physical code.
 for(const digit of '0123456789')for(const key of '0123456789'){
  const event={code:'Numpad'+digit,key,shiftKey:true,target:{tagName:'BODY'},preventDefault(){}};expected=[];actual=[];oracle.dispatch(event);keyboard.down(event);assert.deepEqual(actual,expected,'Keypad character routing');keyboard.up(event);
 }
 for(const flags of [{repeat:true},{ctrlKey:true},{metaKey:true},{altKey:true},{target:{tagName:'INPUT',type:'text'}},{target:{tagName:'TEXTAREA'}},{target:{tagName:'SELECT'}}]){
  const event={code:'Numpad1',key:'1',shiftKey:true,target:{tagName:'BODY'},preventDefault(){},...flags};expected=[];actual=[];oracle.dispatch(event);keyboard.down(event);assert.deepEqual(actual,expected,'Original keypad repeat/modifier/text guard');assert.equal(timers.size,0);
 }
 keyboard.down({code:'Numpad1',key:'End',target:{tagName:'BODY'},preventDefault(){assert.fail('Navigation must not be swallowed');}});
 keyboard.down({code:'Numpad1',key:'1',target:{tagName:'DIV',isContentEditable:true},preventDefault(){assert.fail('Editable content is protected');}});
 assert.equal(timers.size,0);assert.equal(keyboard.presses.size,0);
 console.log('PASS: unchanged original keypad characters, Shift stays on loops 1-10, NumLock navigation ignored, physical release and repeat/modifier/text guards');
}


// Original input-wheel hardening must survive disabling legacy main.js.
{
 const source=fs.readFileSync(path.join(root,'.reference/Ascii-Looper/main.js'),'utf8');
 const begin=source.indexOf("window.addEventListener('wheel', (e) => {");
 assert(begin>=0);const end=source.indexOf('// Force uppercase',begin);
 let originalHandler,originalOptions,nativeHandler,nativeOptions;
 vm.runInNewContext(source.slice(begin,end),{window:{addEventListener(type,fn,options){assert.equal(type,'wheel');originalHandler=fn;originalOptions=options;}}});
 const native={window:{addEventListener(type,fn,options){if(type==='dblclick')return;assert.equal(type,'wheel');nativeHandler=fn;nativeOptions=options;}}};
 vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 assert.equal(typeof nativeHandler,'function','Native adapter must install original wheel protection');
 assert.equal(nativeOptions.capture,originalOptions.capture);assert.equal(nativeOptions.passive,originalOptions.passive);
 let cases=0;
 for(const tagName of ['INPUT','TEXTAREA','SELECT','BUTTON','DIV'])for(const type of ['range','number','text','checkbox','radio','button','file'])for(const shiftKey of [false,true])for(const deltaMode of [0,1,2])for(const deltaY of [-120,0,120]){
  const invoke=handler=>{const events=[];const target={tagName,type,disabled:false,blur(){assert.equal(this,target,'blur receiver');events.push('blur');}};handler({target,shiftKey,deltaY,deltaMode,preventDefault(){events.push('preventDefault');},stopPropagation(){events.push('stopPropagation');}});return events;};
  assert.deepEqual(invoke(nativeHandler),invoke(originalHandler),'Original wheel semantics '+JSON.stringify({tagName,type,shiftKey,deltaMode,deltaY}));++cases;
 }
 console.log('PASS: original wheel protection, capture/passive options, focus/propagation and Shift bypass: '+cases+' cases');
}


// Execute unchanged original reset methods with focused range elements.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8');
 const method=name=>{const start=source.indexOf('    static '+name+'('),end=source.indexOf('\n    }',start)+6;assert(start>=0);return source.slice(start,end);};
 const elements=new Map(),state={syncEnabled:false,loops:Array.from({length:20},()=>({playbackRate:0.63,feedback:0.23}))};
 const document={activeElement:null,getElementById:id=>elements.get(id)||null};
 const original={state,document};vm.createContext(original);
 vm.runInContext(`class Original{${['setLoopSpeed','resetLoopSpeed','setLoopFeedback','resetLoopFeedback'].map(method).join('\n')}};globalThis.reset=(kind,id)=>kind==='speed'?Original.resetLoopSpeed(id):Original.resetLoopFeedback(id);`,original);
 const handlers=new Map(),native={window:{addEventListener(type,fn,options){handlers.set(type,{fn,options});}}};
 vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const installed=handlers.get('dblclick');assert(installed,'Native double-click reset adapter');assert.equal(installed.options.capture,true,'Reset runs before existing native command listener');
 const element=(id,value)=>({id,tagName:'INPUT',type:'range',disabled:false,get value(){return value;},set value(next){value=String(next);},blur(){assert.fail('Original reset retains focus');}});
 let cases=0;
 for(let id=0;id<20;++id)for(const kind of ['speed','fbk'])for(const initial of ['0','0.25','0.63','0.8','1','1.15','2'])for(const sync of [false,true]){
  const key=`loop-${kind}-slider-${id}`,expected=element(key,initial),actual=element(key,initial);
  state.syncEnabled=sync;document.activeElement=expected;elements.set(key,expected);original.reset(kind,id);
  installed.fn({target:actual,preventDefault(){assert.fail('Keep existing event dispatch');},stopPropagation(){assert.fail('Keep existing event dispatch');}});
  assert.equal(actual.value,expected.value,'Original focused reset '+JSON.stringify({id,kind,initial,sync}));++cases;
 }
 for(const change of [{id:'loop-speed-slider-20'},{id:'loop-speed-slider-01'},{id:'loop-speed-slider--1'},{id:'loop-fbk-slider-999'},{id:'loop-vol-slider-0'},{id:'native-master'},{type:'number'},{type:'text'},{tagName:'DIV'},{disabled:true}]){
  const target=Object.assign(element('loop-speed-slider-0','0.63'),change);installed.fn({target});assert.equal(target.value,'0.63','Only supported enabled loop reset sliders');
 }
 installed.fn({target:null});
 console.log('PASS: unchanged original focused Speed/Feedback resets: '+cases+' cases, no blur/event suppression and bounded target guards');
}

// Synchronized speed edits must use the unchanged original setter's ratios/DOM rules.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8');
 const begin=source.indexOf('    static setLoopSpeed('),end=source.indexOf('\n    }',begin)+6;
 const state={syncEnabled:false,loops:Array.from({length:20},()=>({playbackRate:1}))};
 let slider;const document={activeElement:null,getElementById:id=>id===slider?.id?slider:null};
 const original={state,document};vm.createContext(original);
 vm.runInContext(`class Original{${source.slice(begin,end)}};globalThis.setSpeed=(id,v)=>Original.setLoopSpeed(id,v);`,original);
 const native={window:{},document,snapshot:{syncMode:0}};vm.createContext(native);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const a=code.indexOf('        const speedCommand='),b=code.indexOf('        const halfSpeed=',a);
 if(a>=0){assert(b>a);vm.runInContext(code.slice(a,b)+';globalThis.setSpeed=speedCommand;',native);}
 else {const line=code.split('\n').find(s=>s.includes('const queueControl='));native.enabled=()=>true;native.scheduler={enqueue:fn=>native.lastCommand=fn()};vm.runInContext(line+';globalThis.setSpeed=(id,v)=>{queueControl(\"speed\",id,v);return lastCommand;};',native);}
 const element=(id,value)=>({id,get value(){return value;},set value(v){value=String(v);}});
 let cases=0;
 for(let id=0;id<20;++id)for(const sync of [0,1,2])for(const focused of [false,true])
 for(const value of [0.25,0.37,0.379999,0.38,0.5,0.74,0.749999,0.75,1,1.49,1.499999,1.5,2]){
  state.syncEnabled=sync!==0;native.snapshot.syncMode=sync;
  slider=element(`loop-speed-slider-${id}`,'0.63');document.activeElement=focused?slider:null;
  original.setSpeed(id,value);const expected=slider.value;
  slider=element(`loop-speed-slider-${id}`,'0.63');document.activeElement=focused?slider:null;
  const command=native.setSpeed(id,value);
  if(document.activeElement!==slider)slider.value=command.value; // normal acknowledged refresh
  assert.equal(command.action,'speed');assert.equal(command.track,id);
  assert.equal(command.value,state.loops[id].playbackRate,'Original quantization '+JSON.stringify({id,sync,focused,value}));
  assert.equal(slider.value,expected,'Original focused/unfocused range behavior');++cases;
 }
 console.log('PASS: original synchronized speed thresholds and focused range semantics: '+cases+' cases');
}


// Execute the unchanged full reference updater with status-only DOM fixtures.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8');
 const method=name=>{const a=source.indexOf('    static '+name+'('),b=source.indexOf('\n    }',a)+6;assert(a>=0&&b>a);return source.slice(a,b);};
 const elements=new Map(),document={getElementById:id=>elements.get(id)||null};
 const state={loops:[]},original={state,document};vm.createContext(original);
 vm.runInContext(`class UIManager{${method('getLoopAction')}\n${method('updateLoopDisplays')}};globalThis.update=()=>UIManager.updateLoopDisplays(0);`,original);
 const native={window:{}};vm.createContext(native);vm.runInContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 if(!native.window.AionLoopStatus){
  // Reproduce the previous production refresh, rather than failing for a missing helper.
  const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
  const symbols=code.split('\n').find(s=>s.includes('const symbols='));assert(symbols);
  const extra=code.split('\n').find(s=>s.includes('loop-extra-info-')&&s.includes('textContent='));assert(extra);
  vm.runInContext(`window.AionLoopStatus=(t,sampleRate)=>{${symbols};const snapshot={sampleRate};let value;const r={row:{querySelector:()=>({set textContent(v){value=v;}})}};const i=0;${extra};return {symbol:symbols[t.state],text:t.state==='finalizing'?'SAVING':t.state.toUpperCase(),extra:value};};`,native);
 }
 let cases=0;
 for(let id=0;id<20;++id)for(const status of ['empty','armed','recording','playing','stopped','stopping','overdubbing','substituting','multiplying','queued'])
 for(const muted of [false,true])for(const length of [0,1,4800,123456])for(const speed of [.25,.5,1,2]){
  elements.clear();for(const key of [`loop-${id}`,`loop-state-symbol-${id}`,`loop-state-text-${id}`,`loop-extra-info-${id}`])elements.set(key,{isConnected:true,textContent:''});
  const loop={state:status,muted,duration:length/48000,playbackRate:speed,audioBuffer:length?{}:null,wavePeaks:[]};state.loops=Array(id+1).fill(null);state.loops[id]=loop;
  original.update();
  const t={state:status,muted,length,playbackRate:speed};const before=JSON.stringify(t),actual=native.window.AionLoopStatus(t,48000);
  for(const [field,key] of [['symbol','state-symbol'],['text','state-text'],['extra','extra-info']])assert.equal(actual[field],elements.get(`loop-${key}-${id}`).textContent,'Original loop display '+JSON.stringify({id,status,muted,length,speed,field}));
  assert.equal(JSON.stringify(t),before,'Display cannot mutate audio state');++cases;
 }
 assert.deepEqual(JSON.parse(JSON.stringify(native.window.AionLoopStatus({state:'finalizing',muted:false,length:0,playbackRate:1},48000))),{symbol:'[..]',text:'SAVING',extra:''},'Retain native asynchronous finalization status');
 console.log('PASS: unchanged complete loop display updater: '+cases+' state/mute/duration/speed cases; native finalization retained');
}


// Full unchanged global-status updater: capture colour survives mode toggles.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8');
 const method=name=>{const a=source.indexOf('    static '+name+'('),b=source.indexOf('\n    }',a)+6;assert(a>=0&&b>a);return source.slice(a,b);};
 const owned=['mode-overdub','mode-rec-master','mode-substitute','mode-sus','is-recording','is-overdubbing','is-substituting','is-multiplying','is-queued'];
 const fixture=()=>{const classes=new Set(['unrelated',...owned]);return {body:{classList:{add:(...v)=>v.forEach(x=>classes.add(x)),remove:(...v)=>v.forEach(x=>classes.delete(x)),toggle:(v,on)=>on?classes.add(v):classes.delete(v)}},header:{textContent:''},recording:{textContent:'',style:{}},classes};};
 let dom,label='MASTER OUTPUT';
 const state={masterRecording:false,masterChunks:[],undoStack:[],redoStack:[]},document={getElementById:id=>id==='recStatus'?dom.recording:id==='activeCount'?{}:null,querySelector:()=>dom.header,get body(){return dom.body;}};
 const original={state,document,MAX_LOOPS:20,I18n:{t:()=>label},LoopManager:{getActiveCount:()=>0}};vm.createContext(original);
 vm.runInContext(`class UIManager{${method('updateStatus')}\n${method('updateLivePerformanceState')}};globalThis.update=()=>UIManager.updateStatus();`,original);
 const native={window:{},document};vm.createContext(native);vm.runInContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 if(!native.window.AionGlobalStatus){const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8'),lines=code.split('\n').filter(s=>s.includes('document.body.classList.toggle(')||s.includes("document.getElementById('recStatus').textContent="));assert(lines.length>=6);vm.runInContext(`window.AionGlobalStatus=(snapshot,mode)=>{${lines.join('\n')}};`,native);}
 let cases=0;
 for(let id=0;id<20;++id)for(const status of ['empty','armed','recording','playing','stopped','stopping','overdubbing','substituting','multiplying','queued','finalizing'])
 for(const mode of ['normal','overdub','substitute'])for(const sustain of [false,true])for(const queued of [false,true])for(label of ['MASTER OUTPUT','SALIDA MAESTRA','SAÍDA MESTRA']){
  const tracks=Array.from({length:20},()=>({state:'empty'}));tracks[id]={state:status};if(queued)tracks[(id+1)%20]={state:'queued'};
  const owner=tracks.findIndex(t=>['armed','recording','overdubbing','substituting','multiplying'].includes(t.state));
  Object.assign(state,{loops:tracks,isRecording:owner>=0,recordingLoopId:owner,globalOverdubMode:mode==='overdub',globalSubstituteMode:mode==='substitute',globalSusMode:sustain});
  dom=fixture();dom.header.textContent=label;original.update();const expected={classes:[...dom.classes].sort(),title:dom.header.textContent,rec:dom.recording.textContent,color:dom.recording.style.color};
  dom=fixture();dom.header.textContent=label;const snapshot={tracks,midi:{sustain}},before=JSON.stringify(snapshot);native.window.AionGlobalStatus(snapshot,mode,{body:dom.body,header:dom.header,recording:dom.recording,label});
  assert.deepEqual({classes:[...dom.classes].sort(),title:dom.header.textContent,rec:dom.recording.textContent,color:dom.recording.style.color},expected,'Original global status '+JSON.stringify({id,status,mode,sustain,queued,label}));
  assert.equal(JSON.stringify(snapshot),before,'Visual status never mutates native state');++cases;
 }
 console.log('PASS: unchanged global status updater: '+cases+' capture/mode/SUS/queue/label cases; unrelated classes and snapshots retained');
}


// The original LIVE loop cards and updater are the visual oracle.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8').replace(/\r\n/g,'\n');
 const method=name=>{const a=source.indexOf('    static '+name+'('),b=source.indexOf('\n    }',a)+6;assert(a>=0&&b>a);return source.slice(a,b);};
 const native={window:{}};vm.createContext(native);vm.runInContext(fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8'),native);vm.runInContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 assert.equal(typeof native.window.AionLiveLoopMarkup,'function','Original LIVE PERFORMANCE must contain native loop cards');
 const colours=fs.readFileSync(path.join(root,'resources/ui/Modules/effects.js'),'utf8').match(/const effectColors = \{[\s\S]*?\};/)[0];
 let node;const original={document:{getElementById:()=>node},window:{}};vm.createContext(original);
 vm.runInContext(`const state={loops:[],customEffects:{},samplers:[]};${colours};class UIManager{${['createEffectToggleHTML','generateEffectsControlsHTML','generateLiveLoopHTML','updateLiveLoop','updateLivePerformanceState'].map(method).join('\n')}};globalThis.render=(t,id)=>UIManager.generateLiveLoopHTML(t,id);globalThis.update=(t,id)=>{state.loops[id]=t;UIManager.updateLiveLoop(id);};`,original);
 let markupCases=0,statusCases=0;
 for(let id=0;id<20;++id)for(const status of ['empty','armed','recording','playing','stopped','stopping','overdubbing','substituting','multiplying','queued'])for(const reverse of [false,true]){
  const t={state:status,reverse,name:'',effects:{reverse},signalChain:'QCATFODBVKZG'};
  const tracks=Array.from({length:20},()=>({...t}));
  assert.equal(native.window.AionLiveLoopMarkup({tracks})[id],original.render(t,id),'Unchanged original live-card layout');++markupCases;
  for(const name of ['', 'Guitarra Á 😀', '<tag> " &', 'a'.repeat(4096)]){
   const text={style:{}},strong={style:{}},label={style:{}};node={className:'old',querySelector:selector=>selector==='.live-state-text'?text:selector==='strong'?strong:selector==='.loop-header span:not(.live-state-text)'?label:null};
   original.update({...t,name},id);const actual=native.window.AionLiveLoopStatus({...t,name},id);
   assert.equal(actual.className,node.className);assert.equal(actual.text,text.textContent);assert.equal(actual.color,text.style.color);assert.equal(actual.name,label.textContent);++statusCases;
  }
 }
 assert.equal(native.window.AionLiveLoopStatus({state:'finalizing',name:''},0).text,'SAVING','Retain native asynchronous finalization status');
 for(const name of ['generateLiveLoopHTML','updateLivePerformanceState'])assert(fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8').replace(/\r\n/g,'\n').includes(method(name)),'Keep copied original live presentation '+name);
 let panelCases=0;
 native.document=original.document;
 vm.runInContext(`globalThis.panel=tracks=>{state.loops=tracks;UIManager.updateLivePerformanceState();};`,original);
 const states=['empty','armed','recording','playing','stopped','stopping','overdubbing','substituting','multiplying','queued','finalizing'];
 const panelFixture=()=>{const classes=new Set(['unrelated','live-recording','live-armed','live-playing','live-stopped']);node={classList:{add:(...v)=>v.forEach(x=>classes.add(x)),remove:(...v)=>v.forEach(x=>classes.delete(x))}};return classes;};
 for(const a of states)for(const b of states){const tracks=[{state:a},{state:b}];let classes=panelFixture();original.panel(tracks);const expected=[...classes].sort();classes=panelFixture();native.window.AionLivePanelState({tracks});assert.deepEqual([...classes].sort(),expected,'Original LIVE recording > armed > playing > stopped '+a+'/'+b);++panelCases;}
 console.log('PASS: original LIVE cards '+markupCases+' markup / '+statusCases+' updater / '+panelCases+' panel-priority cases; names/quotes/Unicode and native finalization retained');
}

// LIVE mixer loop controls keep original markup and mute/solo presentation.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8').replace(/\r\n/g,'\n');
 const method=name=>{const a=source.indexOf('    static '+name+'(',source.indexOf('class MasterMixManager')),b=source.indexOf('\n    }',a)+6;assert(a>=0&&b>a);return source.slice(a,b);};
 const adapter=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8').replace(/\r\n/g,'\n');assert(adapter.includes(method('renderLive')),'Keep unchanged original LIVE mixer renderer');
 const native={window:{}};vm.createContext(native);vm.runInContext(adapter,native);
 const original={};vm.createContext(original);vm.runInContext(`const state={inputs:[],samplers:[],masterMixVolume:0};class MasterMixManager{${method('renderLive')}}globalThis.render=tracks=>{state.loops=tracks.map((t,id)=>({...t,id,audioBuffer:t.length>0}));state.soloState={active:tracks.some(t=>t.solo),loopId:tracks.findIndex(t=>t.solo)};const c={};MasterMixManager.renderLive(c);return c.innerHTML;};`,original);
 let cases=0;
 for(let id=0;id<20;++id)for(const volume of [0,0.01,0.5,1,2])for(const muted of [false,true])for(const owner of [-1,id,(id+1)%20])for(const length of [0,48000]){
  const tracks=Array.from({length:20},(_,i)=>({volume:i===id?volume:1,muted:i===id&&muted,solo:i===owner,length:i===id?length:0}));
  assert.equal(native.window.AionLiveMixerMarkup({tracks}),original.render(tracks),'Original loop strip volume/mute/solo/clip markup');++cases;
 }
 const controller=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const wheel=/bind\(strip,'wheel',(e=>\{[^\n]+\})\);/.exec(controller);assert(wheel,'Actual production LIVE wheel handler');
 const oracleMarkup=original.render([{volume:1,muted:false,solo:false,length:1}]);
 const oracleWheel=Array.from(oracleMarkup.matchAll(/onwheel="([^"]+)"/g),m=>m[1]).find(s=>s.includes('UIManager.setLoopVolume'));assert(oracleWheel);
 let oracleCommands=[],oracleVolume={value:1};const oracleContext={document:{getElementById:()=>oracleVolume},UIManager:{setLoopVolume:(...v)=>oracleCommands.push(v)},Math,parseFloat};vm.createContext(oracleContext);
 let enabled=true,commands=[],volume={value:1};const ctx={volume,enabled:()=>enabled,i:7,queueControl:(...v)=>commands.push(v),Math,Number};vm.createContext(ctx);vm.runInContext('globalThis.wheel='+wheel[1],ctx);
 let wheelCases=0;
 for(const start of [0,0.01,0.03,0.5,1,1.97,1.99,2])for(const deltaY of [-120,0,120])for(const active of [false,true]){
  enabled=active;commands=[];volume.value=start;let prevented=false;ctx.wheel({deltaY,preventDefault:()=>prevented=true});assert(prevented);
  if(active){oracleVolume.value=start;oracleCommands=[];oracleContext.event={deltaY,preventDefault:()=>{}};vm.runInContext('(()=>{'+oracleWheel+'})()',oracleContext);assert.equal(Number(volume.value),Number(oracleVolume.value),'Unchanged original strip wheel value');assert.deepEqual(commands,[['volume',7,Number(oracleCommands[0][1])]]);}else{assert.equal(volume.value,start);assert.deepEqual(commands,[]);}++wheelCases;
 }
 console.log('PASS: original LIVE mixer '+cases+' complete markup cases / '+wheelCases+' production wheel clamp/disabled cases; original source retained');
}

// LIVE master + InputId 0 strips reuse the unchanged original renderer markup
// and route through existing masterGain and InputMixer commands.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8').replace(/\r\n/g,'\n');
 const method=name=>{const a=source.indexOf('    static '+name+'(',source.indexOf('class MasterMixManager')),b=source.indexOf('\n    }',a)+6;assert(a>=0&&b>a);return source.slice(a,b);};
 const adapter=fs.readFileSync(path.join(root,'resources/native/loop-view.js'),'utf8').replace(/\r\n/g,'\n');
 const native={window:{}};vm.createContext(native);vm.runInContext(adapter,native);
 const original={};vm.createContext(original);
 vm.runInContext(`const state={inputs:[],samplers:[],masterMixVolume:0};class MasterMixManager{${method('renderLive')}}globalThis.render=fixture=>{state.inputs=fixture.inputs??[];state.masterMixVolume=fixture.masterMixVolume??0;const tracks=fixture.tracks;state.loops=tracks.map((t,id)=>({...t,id,audioBuffer:t.length>0}));state.soloState={active:tracks.some(t=>t.solo),loopId:tracks.findIndex(t=>t.solo)};const c={};MasterMixManager.renderLive(c);return c.innerHTML;};`,original);
 let cases=0;
 for(const master of [0,0.5,1,2])for(const fader of [0,0.01,0.75,1,2])for(const mute of [false,true]){
  const tracks=Array.from({length:20},(_,i)=>({volume:i===0?fader:1,muted:i===0&&mute,solo:false,length:i===3?48000:0}));
  const fixture={tracks,inputs:[{id:0,name:'INPUT 0',volume:fader,monitor:!mute}],masterMixVolume:master};
  const snapshot={tracks,mixer:{inputs:[{inputId:0,fader,mute}]},masterGain:master};
  assert.equal(native.window.AionLiveMixerMarkup(snapshot),original.render(fixture),'Original LIVE master/InputId 0 strip markup');++cases;
 }
 const tracks=[{volume:1,muted:false,solo:false,length:0}];
 assert.equal(native.window.AionLiveMixerMarkup({tracks}),original.render({tracks,inputs:[],masterMixVolume:0}),'Missing mixer/masterGain fields retain the original empty projection');
 const controller=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').replace(/\r\n/g,'\n');
 for(const needle of [
  "document.getElementById('live_mm_slider_master_vol')","setParameter('masterGain',value)",
  "document.getElementById('live_mm_slider_in_0')","sendMixer({fader:value})",
  "document.getElementById('live_mm_mute_in_0')","sendMixer({mute:!current.mute})",
  "window.AionRenderLoopMeter(liveMasterRow.meter","window.AionRenderLoopMeter(liveInputRow.meter","liveMasterRow.volume.disabled=!active",
  "liveInputRow.volume.disabled=!active","liveInputRow.mute.disabled=!active"
 ])assert(controller.includes(needle),'Production LIVE master/input integration '+needle);
 assert(!controller.includes('Master RMS/held-peak metering is unavailable in the LIVE strip'),'LIVE master meter no longer uses the unavailable placeholder');
 assert(!controller.includes("meter.setAttribute('aria-disabled','true')"),'No LIVE meter is marked aria-disabled as a placeholder');
 assert(!controller.includes("container.querySelector('.live-mixer-console').firstElementChild.remove()"),'Master strip is retained in the LIVE console');
 console.log('PASS: original LIVE master + InputId 0 strip markup '+cases+' complete cases; existing masterGain/InputMixer command routing retained');
}

// Native LIVE strip meter mapping: linear stereo RMS/held peak from the audio
// owner becomes the original -60..0 dBFS rail; the GUI never invents RMS from
// a block peak, and nonfinite/silence inputs stay finite and clear.
{
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const meter=native.window.AionLoopMeter,render=native.window.AionRenderLoopMeter;
 const near=(a,b,label)=>{assert(Number.isFinite(a)&&Math.abs(a-b)<1e-9,label+': '+a+' vs '+b);};
 const silence=meter({});near(silence.rms,0,'silence RMS');near(silence.peak,0,'silence peak');near(silence.peakDb,-60,'silence dBFS');near(silence.rmsPercent,0,'silence RMS percent');near(silence.peakPercent,0,'silence peak percent');assert.equal(silence.clipped,false);
 const stereo=meter({meterRmsLeft:.5,meterRmsRight:.5,meterPeakLeft:1,meterPeakRight:.25,meterClipped:true});
 near(stereo.rms,.5,'opposite-channel RMS never cancels');near(stereo.peak,1,'held peak takes the louder channel');near(stereo.peakDb,0,'unity peak dBFS');near(stereo.peakPercent,100,'unity peak percent');assert.equal(stereo.clipped,true);
 const left=meter({meterRmsLeft:.5,meterRmsRight:0,meterPeakLeft:.5,meterPeakRight:0});
 near(left.rms,Math.sqrt(.125),'stereo RMS energy average');near(left.peak,.5,'left peak');near(left.peakDb,20*Math.log10(.5),'half peak dBFS');near(left.peakPercent,(20*Math.log10(.5)+60)/60*100,'half peak percent');
 const invalid=meter({meterRmsLeft:NaN,meterRmsRight:-1,meterPeakLeft:Infinity,meterPeakRight:'bad',meterClipped:false});
 near(invalid.rms,0,'nonfinite RMS guard');near(invalid.peak,0,'nonfinite peak guard');near(invalid.peakDb,-60,'nonfinite peak dB');assert.equal(invalid.clipped,false);
 const makeElement=()=>{
  const peak={hidden:false},readout={textContent:''},label={textContent:''},rail={isConnected:false},props={},attrs={},classes=new Set();
  const el={style:{setProperty:(name,value)=>{props[name]=value;}},classList:{toggle:(name,on)=>on?classes.add(name):classes.delete(name)},setAttribute:(name,value)=>{attrs[name]=value;},querySelector:selector=>selector==='.vu-rail'?rail:selector==='.vu-peak'?peak:selector==='.vu-readout'?readout:selector==='.vu-label'?label:null};
  return {el,peak,readout,props,attrs,classes};
 };
 let fixture=makeElement();render(fixture.el,silence);
 assert.equal(fixture.props['--vu-rms'],'0.0%');assert.equal(fixture.props['--vu-peak'],'0.0%');assert.equal(fixture.peak.hidden,true);assert.equal(fixture.readout.textContent,'−∞ dBFS');assert.equal(fixture.attrs['aria-valuenow'],'-60.0');assert.equal(fixture.attrs.role,'meter');assert(!fixture.classes.has('vu-clipped'));
 fixture=makeElement();render(fixture.el,stereo);
 assert.equal(fixture.props['--vu-rms'],'90.0%');assert.equal(fixture.props['--vu-peak'],'100.0%');assert.equal(fixture.readout.textContent,'CLIP');assert.equal(fixture.attrs['aria-valuenow'],'0.0');assert(fixture.classes.has('vu-clipped'));
 const ascii=native.window.AionRenderAsciiLoopMeter;
 const makeAscii=()=>{
  const attrs={},classes=new Set(),style={color:''};let text='',writes=0;
  const el={style,classList:{toggle:(name,on)=>on?classes.add(name):classes.delete(name)},setAttribute:(name,value)=>{attrs[name]=value;},getAttribute:name=>attrs[name]};
  Object.defineProperty(el,'textContent',{get:()=>text,set:value=>{text=String(value);++writes;}});
  return {el,attrs,classes,style,text:()=>text,writes:()=>writes};
 };
 const quiet=' '.repeat(20),cellsFor=percent=>Math.max(0,Math.min(20,Math.round(percent/5)));
 const renderBoth=(source,label)=>{
  const projected=meter(source),live=makeElement(),main=makeAscii();
  render(live.el,projected);ascii(main.el,projected);
  assert.equal(main.text().length,20,label+' keeps the twenty-cell width');
  assert.equal(main.attrs['aria-valuenow'],live.attrs['aria-valuenow'],label+' main/LIVE share the projected held peak');
  assert.equal(main.attrs['aria-valuetext'],live.readout.textContent,label+' main/LIVE share the readable level');
  return {projected,text:main.text(),main};
 };
 let main=makeAscii();ascii(main.el,silence);
 assert.equal(main.text(),quiet);assert.equal(main.attrs['aria-valuetext'],'−∞ dBFS');assert.equal(main.attrs['aria-valuenow'],'-60.0');assert.equal(main.attrs.role,'meter');assert(main.el.title.includes('RMS')&&main.el.title.includes('held peak')&&main.el.title.includes('CLIP'));assert.equal(main.style.color,'');
 main=makeAscii();ascii(main.el,invalid);assert.equal(main.text(),quiet,'nonfinite fields stay quiet');assert.equal(main.attrs['aria-valuetext'],'−∞ dBFS');
 const low=renderBoth({meterRmsLeft:.01,meterRmsRight:.01,meterPeakLeft:.02,meterPeakRight:.02},'low');
 const mid=renderBoth({meterRmsLeft:.1,meterRmsRight:.1,meterPeakLeft:.2,meterPeakRight:.2},'mid');
 const full=renderBoth({meterRmsLeft:1,meterRmsRight:1,meterPeakLeft:1,meterPeakRight:1},'full');
 const barCount=text=>[...text].filter(character=>character==='|').length;
 assert(barCount(low.text)>0&&barCount(low.text)<barCount(mid.text)&&barCount(mid.text)<barCount(full.text),'RMS cells grow with the projected level');
 assert(low.text.indexOf('^')<mid.text.indexOf('^')&&mid.text.indexOf('^')<full.text.indexOf('^'),'peak marker tracks the projected peak');
 assert.equal(full.text[19],'^');assert.equal(barCount(full.text),19);assert(!full.text.includes(' '),'full scale fills all cells');
 assert.equal(barCount(low.text),cellsFor(low.projected.rmsPercent));assert.equal(low.text.indexOf('^'),Math.max(0,Math.min(19,cellsFor(low.projected.peakPercent)-1)));
 const clipped=renderBoth({meterRmsLeft:.5,meterRmsRight:.5,meterPeakLeft:1,meterPeakRight:.25,meterClipped:true},'opposite-phase stereo clip');
 assert.equal(clipped.text[19],'!');assert.equal(clipped.main.attrs['aria-valuetext'],'CLIP');assert(clipped.main.classes.has('ascii-vu-clipped'));assert.equal(clipped.main.style.color,'#ff8585');
 assert.equal(clipped.main.text(),[...clipped.main.text()].map((character,index)=>index===19?'!':index<18?'|':' ').join(''),'stereo energy never cancels and clip fills the rail');
 ascii(clipped.main.el,silence);assert.equal(clipped.main.style.color,'');assert(!clipped.main.classes.has('ascii-vu-clipped'),'clip cue clears with the latched state');
 const asymmetric=renderBoth({meterRmsLeft:.8,meterRmsRight:.2,meterPeakLeft:.9,meterPeakRight:.1},'asymmetric stereo');
 near(asymmetric.projected.rms,Math.sqrt((.8*.8+.2*.2)/2),'asymmetric stereo RMS keeps both channels');near(asymmetric.projected.peak,.9,'asymmetric stereo uses the louder held peak');assert(asymmetric.text.includes('^'),'asymmetric stereo still shows a peak marker');
 const decay=makeAscii();ascii(decay.el,full.projected);const writes=decay.writes();ascii(decay.el,full.projected);assert.equal(decay.writes(),writes,'unchanged meter skips DOM text writes');ascii(decay.el,silence);assert.equal(decay.text(),quiet,'decay clears the ASCII rail');assert.equal(decay.writes(),writes+1);
 const legacy=meter({peak:1,meterRmsLeft:0,meterRmsRight:0,meterPeakLeft:0,meterPeakRight:0,meterClipped:false});
 main=makeAscii();ascii(main.el,legacy);assert.equal(main.text(),quiet,'main ASCII meter ignores the contradictory legacy peak field');
 main=makeAscii();ascii(main.el,{peak:1,clipped:false});assert.equal(main.text(),quiet,'legacy-only track data cannot invent RMS');
 console.log('PASS: main ASCII VU uses shared native RMS/held-peak projection, 20 cells, peak/clip markers, silence/nonfinite/legacy guards and conditional DOM writes');
 console.log('PASS: native LIVE strip meter maps real stereo RMS/held peak, silence/nonfinite guards and original ASCII VU DOM without fake peak-derived RMS');
}
// LIVE master strip refresh renders the native pre-limiter performed-mix
// recordMeter through the shared AionLoopMeter/AionRenderLoopMeter projection
// and restores its performed-mix description after renderer initialization.
{
 const controls={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),controls);
 const render=controls.window.AionRenderLoopMeter,project=controls.window.AionLoopMeter;
 const title='RMS / held sample peak · dBFS (pre-limiter performed M-tap mix after faders/pan/mute and master gain; excludes monitor/click)';
 const label='Master pre-limiter performed mix level';
 const makeMeter=()=>{
  const peak={hidden:false},readout={textContent:''},labelNode={textContent:''},rail={isConnected:false},props={},attrs={},classes=new Set();
  const el={title:'',style:{setProperty:(name,value)=>{props[name]=value;}},classList:{toggle:(name,on)=>on?classes.add(name):classes.delete(name)},setAttribute:(name,value)=>{attrs[name]=value;},removeAttribute:name=>{delete attrs[name];},querySelector:selector=>selector==='.vu-rail'?rail:selector==='.vu-peak'?peak:selector==='.vu-readout'?readout:selector==='.vu-label'?labelNode:null};
  return {el,peak,readout,props,attrs,classes};
 };
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').replace(/\r\n/g,'\n');
 const start=source.indexOf('            if(liveMasterRow){'),end=source.indexOf('            if(liveInputRow){',start);
 assert(start>=0&&end>start,'Locate production LIVE master refresh block');
 const refresh=source.slice(start,end);
 const makeContext=recordMeter=>{
  const meter=makeMeter();
  const liveMasterRow={volume:{value:'',disabled:false},label:{textContent:''},meter:meter.el};
  return {meter,liveMasterRow,context:{snapshot:{masterGain:0.42,recordMeter,masterPeak:0.9,inputMeter:{rmsLeft:0.1,rmsRight:0.1,peakLeft:0.1,peakRight:0.1,clipped:false}},document:{activeElement:null},active:true,liveMasterRow,window:{AionRenderLoopMeter:render,AionLoopMeter:project}}};
 };
 let fixture=makeContext({rmsLeft:0.5,rmsRight:0.25,peakLeft:0.5,peakRight:0.25,clipped:false});
 vm.runInNewContext(refresh,fixture.context);
 assert.equal(fixture.meter.el.title,title,'First LIVE master refresh sets the pre-limiter performed-mix description');
 assert.equal(fixture.meter.attrs['aria-label'],label,'First LIVE master refresh sets the performed-mix aria-label');
 assert.equal(fixture.meter.attrs['aria-disabled'],undefined,'LIVE master meter is active, not a placeholder');
 assert.equal(fixture.meter.attrs.role,'meter','LIVE master meter exposes the shared meter role');
 assert.equal(fixture.meter.readout.textContent,'-6.0 dBFS','LIVE master meter presents the native recordMeter held peak, not block masterPeak');
 assert.equal(fixture.meter.attrs['aria-valuenow'],'-6.0');assert.equal(fixture.meter.attrs['aria-valuetext'],'-6.0 dBFS');
 assert.equal(fixture.meter.props['--vu-rms'],'86.6%');assert.equal(fixture.meter.props['--vu-peak'],'90.0%');
 assert.equal(fixture.meter.el.title.includes('stereo loop output'),false,'LIVE master meter never keeps the loop-output description');
 fixture=makeContext({rmsLeft:1.5,rmsRight:1.5,peakLeft:1.5,peakRight:1.5,clipped:true});
 vm.runInNewContext(refresh,fixture.context);vm.runInNewContext(refresh,fixture.context);
 assert.equal(fixture.meter.el.title,title,'Repeated LIVE master refreshes retain the performed-mix description');
 assert.equal(fixture.meter.attrs['aria-label'],label,'Repeated LIVE master refreshes retain the performed-mix aria-label');
 assert.equal(fixture.meter.readout.textContent,'CLIP','LIVE master meter presents the native recordMeter clip latch');
 assert(fixture.meter.classes.has('vu-clipped'),'LIVE master meter reflects recordMeter clipping');
 fixture=makeContext({rmsLeft:0,rmsRight:0,peakLeft:0,peakRight:0,clipped:false});
 vm.runInNewContext(refresh,fixture.context);
 assert.equal(fixture.meter.readout.textContent,'−∞ dBFS','LIVE master silence stays finite from native recordMeter');
 assert.equal(fixture.meter.props['--vu-rms'],'0.0%');assert.equal(fixture.meter.props['--vu-peak'],'0.0%');
 fixture=makeContext(undefined);
 vm.runInNewContext(refresh,fixture.context);
 assert.equal(fixture.meter.readout.textContent,'−∞ dBFS','Missing recordMeter stays silent without inventing a level');
 console.log('PASS: LIVE master meter renders native pre-limiter recorded-mix RMS/held-peak/clip with performed-mix title/aria-label after refresh');
}

// LIVE input strip refresh must restore its input-specific meter description
// after AionRenderLoopMeter's first initialization applies the loop-output one.
{
 const controls={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),controls);
 const render=controls.window.AionRenderLoopMeter,project=controls.window.AionLoopMeter;
 const makeMeter=()=>{
  const peak={hidden:false},readout={textContent:''},label={textContent:''},rail={isConnected:true},props={},attrs={},classes=new Set();
  const el={title:'',style:{setProperty:(name,value)=>{props[name]=value;}},classList:{toggle:(name,on)=>on?classes.add(name):classes.delete(name)},setAttribute:(name,value)=>{attrs[name]=value;},querySelector:selector=>selector==='.vu-rail'?rail:selector==='.vu-peak'?peak:selector==='.vu-readout'?readout:selector==='.vu-label'?label:null};
  return {el,attrs};
 };
 const rendered=makeMeter();render(rendered.el,project({}));
 assert(rendered.el.title.includes('stereo loop output'),'Renderer initialization defaults to the loop-output meter description');
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').replace(/\r\n/g,'\n');
 const start=source.indexOf('            if(liveInputRow){'),end=source.indexOf('            liveMixerRows.forEach',start);
 assert(start>=0&&end>start,'Locate production LIVE input refresh block');
 const refresh=source.slice(start,end);
 const makeContext=()=>{
  const meter=makeMeter();
  const liveInputRow={volume:{value:'',disabled:false},label:{textContent:''},mute:{disabled:false,style:{},setAttribute(){}},meter:meter.el};
  return {meter,liveInputRow,context:{snapshot:{mixer:{inputs:[{fader:0.8,mute:false}]},inputMeter:{peakLeft:0.5,peakRight:0.25}},document:{activeElement:null},active:true,liveInputRow,window:{AionRenderLoopMeter:render,AionLoopMeter:project}}};
 };
 let fixture=makeContext();
 vm.runInNewContext(refresh,fixture.context);
 assert.equal(fixture.meter.el.title,'RMS / held sample peak · dBFS (input post-FX/fader/pan, before mute/solo)','First LIVE refresh preserves the input post-FX/fader/pan before-mute/solo description');
 assert.equal(fixture.meter.attrs['aria-label'],'Input 0 capture level','First LIVE refresh sets the input capture aria-label');
 fixture=makeContext();
 vm.runInNewContext(refresh,fixture.context);vm.runInNewContext(refresh,fixture.context);
 assert.equal(fixture.meter.el.title,'RMS / held sample peak · dBFS (input post-FX/fader/pan, before mute/solo)','Repeated LIVE refreshes retain the input meter description');
 assert.equal(fixture.meter.attrs['aria-label'],'Input 0 capture level','Repeated LIVE refreshes retain the input capture aria-label');
 assert.equal(fixture.meter.el._vu.readout.textContent,'-6.0 dBFS','Input meter still renders the native held peak after restoring its description');
 console.log('PASS: LIVE input meter keeps input post-FX/fader/pan before-mute/solo description and Input 0 capture level aria-label after renderer initialization and refresh');
}

// Actual MIDI status renderer keeps main and LIVE aliases on one binding.
{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),a=source.indexOf('        for(let i=0;i<20;++i)for(const [kind,base]'),b=source.indexOf('        for(let i=0;i<33;++i)',a);assert(a>=0&&b>a);
 let nodes={};const context={document:{getElementById:id=>nodes[id]}};vm.createContext(context);let cases=0;
 for(let id=0;id<20;++id)for(const cc of [0,27,127])for(const channel of [0,1,16])for(const learning of [false,true])for(const bound of [false,true]){
  nodes={};for(let i=0;i<20;++i)for(const name of [`loop-vol-slider-${i}`,`loop-pan-slider-${i}`,`live_mm_slider_l_${i}`])nodes[name]={style:{}};
  context.midi={learnTarget:learning?33+id:-1,bindings:new Array(73).fill(0)};context.midi.bindings[33+id]=bound?2|(cc<<2)|(channel<<9):0;const before=JSON.stringify(context.midi);
  vm.runInContext(source.slice(a,b),context);
  for(let i=0;i<20;++i){const main=nodes[`loop-vol-slider-${i}`],live=nodes[`live_mm_slider_l_${i}`];assert.equal(live.title,main.title,'Both views describe one CC binding');assert.equal(live.style.outline,main.style.outline,'Both views share learn status');assert.equal(!!live.style.outline,learning&&i===id,'Only the owning target highlights');}
  assert.equal(JSON.stringify(context.midi),before,'Rendering never changes mapping state');++cases;
 }
 console.log('PASS: production shared main/LIVE CC status renderer: '+cases+' target/CC/channel/learn/bound cases; mappings immutable');
}

// Requested direct MIDI Learn aliases for original main action buttons.
{
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),native);
 assert.equal(typeof native.window.AionMidiLearnTarget,'function','Loop action buttons need direct MIDI Learn routing');
 for(let i=0;i<20;++i){assert.equal(native.window.AionMidiLearnTarget(`loop-action-${i}`),i);assert.equal(native.window.AionMidiLearnTarget(`loop-vol-slider-${i}`),33+i);assert.equal(native.window.AionMidiLearnTarget(`live_mm_slider_l_${i}`),33+i);assert.equal(native.window.AionMidiLearnTarget(`loop-pan-slider-${i}`),53+i);}
 for(const id of ['loop-action-20','loop-action--1','loop-action-0-extra','loop-action-1.5','live-loop-0','loop-0-reverse','native-stop-all','map-midi-0'])assert.equal(native.window.AionMidiLearnTarget(id),-1,'Only migrated primary actions and expression controls may learn');
 console.log('PASS: direct MIDI Learn routing for 20 original main action buttons and retained 60 slider aliases; unsupported targets excluded');
}

// Exercise actual context-menu dispatch, including disabled and unsupported IDs.
{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),a=source.indexOf("    document.addEventListener('contextmenu'"),b=source.indexOf('    const kbd=',a);assert(a>=0&&b>a);
 let listener,requests=[];const context={window:{},document:{addEventListener:(kind,fn)=>{assert.equal(kind,'contextmenu');listener=fn;}},send:request=>{requests.push({...request});return Promise.resolve({ok:true});},listDevices(){},notify:message=>assert.fail(message)};vm.createContext(context);vm.runInContext(source,context);vm.runInContext(source.slice(a,b),context);let cases=0;
 for(let i=0;i<20;++i)for(const id of [`loop-action-${i}`,`loop-vol-slider-${i}`,`loop-pan-slider-${i}`,`live_mm_slider_l_${i}`])for(const shiftKey of [false,true])for(const disabled of [false,true]){
  requests=[];let prevented=false;listener({target:{id,disabled},shiftKey,preventDefault(){prevented=true;}});const target=context.window.AionMidiLearnTarget(id);
  assert.equal(prevented,!disabled);assert.deepEqual(requests,disabled?[]:[{action:shiftKey?'clear':'learn',target}]);++cases;
 }
 for(const id of ['loop-action-20','native-stop-all','loop-action--1','loop-action-0-extra','loop-0-reverse']){requests=[];listener({target:{id},preventDefault:()=>assert.fail('Unported control intercepted')});assert.deepEqual(requests,[]);}
 const x=source.indexOf('        for(let i=0;i<33;++i)'),y=source.indexOf('\n    }};',x);assert(x>=0&&y>x);let nodes={};context.document.getElementById=id=>nodes[id];let viewCases=0;
 for(let id=0;id<20;++id)for(const kind of [0,1,2,3])for(const number of [0,127])for(const channel of [0,16])for(const learning of [false,true]){
  nodes={};for(let i=0;i<33;++i)nodes['map-midi-'+i]={style:{}};for(let i=0;i<20;++i){nodes['loop-action-'+i]={style:{}};const header={style:{}};nodes['live-loop-'+i]={querySelector:selector=>selector==='.loop-header'?header:null};const mainHeader={style:{}};nodes['loop-'+i]={querySelector:selector=>selector==='.loop-header'?mainHeader:null};}
  context.midi={learnTarget:learning?id:-1,bindings:new Array(73).fill(0)};context.midi.bindings[id]=kind?kind|(number<<2)|(channel<<9):0;const before=JSON.stringify(context.midi);vm.runInContext(source.slice(x,y),context);
  for(let i=0;i<20;++i){assert.equal(nodes['loop-action-'+i].style.outline,nodes['map-midi-'+i].style.outline);assert.equal(!!nodes['loop-action-'+i].style.outline,learning&&i===id);assert.equal(nodes['live-loop-'+i].querySelector('.loop-header').style.outline,nodes['map-midi-'+i].style.outline,'LIVE header mirrors the shared action binding');assert.equal(nodes['loop-'+i].querySelector('.loop-header').style.outline,nodes['map-midi-'+i].style.outline,'Main header mirrors the shared action binding');}
  assert.equal(JSON.stringify(context.midi),before);++viewCases;
 }
 console.log('PASS: production context-menu '+cases+' control/modifier/disabled cases; action/mapping learn highlight '+viewCases+' shared immutable-state cases');
}

// LIVE header learning must follow the actual header ancestry, never the FX/card.
{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8');
 let listener,requests=[];const context={window:{},document:{addEventListener:(kind,fn)=>{assert.equal(kind,'contextmenu');listener=fn;}},send:request=>{requests.push({...request});return Promise.resolve({ok:true});},listDevices(){},notify:message=>assert.fail(message)};
 vm.createContext(context);vm.runInContext(source,context);
 assert.equal(typeof context.window.AionMidiElementTarget,'function','LIVE headers need direct MIDI Learn routing');
 const a=source.indexOf("    document.addEventListener('contextmenu'"),b=source.indexOf('    const kbd=',a);assert(a>=0&&b>a);vm.runInContext(source.slice(a,b),context);
 let cases=0;
 for(let i=0;i<20;++i)for(const hit of ['header','inner','number','name','state','fx','card'])for(const shiftKey of [false,true])for(const disabled of [false,true]){
  const main={disabled},row={id:'live-loop-'+i,querySelector:selector=>selector==='.loop-header'?header:null};
  const header={closest:selector=>selector==='[id^="live-loop-"]'?row:null};
  const element={id:'',ownerDocument:{getElementById:id=>id==='loop-action-'+i?main:null},closest:selector=>selector==='.loop-header'&&!['fx','card'].includes(hit)?header:null};
  const expected=!disabled&&!['fx','card'].includes(hit);requests=[];let prevented=false;
  listener({target:element,shiftKey,preventDefault(){prevented=true;}});
  assert.equal(prevented,expected,hit);assert.deepEqual(requests,expected?[{action:shiftKey?'clear':'learn',target:i}]:[]);++cases;
 }
 for(const id of ['live-loop-20','live-loop--1','live-loop-0-extra','live-drone-0']){
  const row={id,querySelector:()=>header},header={closest:()=>row};
  assert.equal(context.window.AionMidiElementTarget({ownerDocument:{getElementById:()=>({disabled:false})},closest:()=>header}),-1,'Unsupported LIVE owners rejected');
 }
 assert.equal(context.window.AionMidiElementTarget({id:'live-loop-0'}),-1,'Card itself is not a header');
 console.log('PASS: production LIVE header/descendant learn and clear, disabled/FX/card exclusion: '+cases+' cases');
}

// Main headers mirror their existing short-action surface, excluding nested controls.
{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8');
 let listener,requests=[];const context={window:{},document:{addEventListener:(kind,fn)=>{assert.equal(kind,'contextmenu');listener=fn;}},send:request=>{requests.push({...request});return Promise.resolve({ok:true});},listDevices(){},notify:message=>assert.fail(message)};
 vm.createContext(context);vm.runInContext(source,context);const a=source.indexOf("    document.addEventListener('contextmenu'"),b=source.indexOf('    const kbd=',a);assert(a>=0&&b>a);vm.runInContext(source.slice(a,b),context);
 let cases=0;
 const excluded=['input','canvas','button','label','select','textarea','a'];
 for(let i=0;i<20;++i)for(const hit of ['header','number','identity','signal','vu','state','symbol','text','extra','summary',...excluded,'controls','card'])for(const shiftKey of [false,true])for(const disabled of [false,true]){
  const main={disabled},row={id:'loop-'+i,querySelector:selector=>selector==='.loop-header'?header:null};
  const header={closest:selector=>selector==='[id^="loop-"]'?row:null};
  const element={id:'',ownerDocument:{getElementById:id=>id==='loop-action-'+i?main:null},closest:selector=>selector==='button,input,select,label,textarea,a,canvas'&&excluded.includes(hit)?{}:selector==='.loop-header'&&!['controls','card'].includes(hit)?header:null};
  const expected=!disabled&&!excluded.includes(hit)&&!['controls','card'].includes(hit);requests=[];let prevented=false;
  listener({target:element,shiftKey,preventDefault(){prevented=true;}});
  assert.equal(prevented,expected,hit);assert.deepEqual(requests,expected?[{action:shiftKey?'clear':'learn',target:i}]:[]);++cases;
 }
 for(const id of ['loop-20','loop--1','loop-0-extra','loop-wrapper-0']){
  const row={id,querySelector:()=>header},header={closest:selector=>selector==='[id^="loop-"]'?row:null};
  const element={id:'',ownerDocument:{getElementById:()=>({disabled:false})},closest:selector=>selector==='.loop-header'?header:null};
  assert.equal(context.window.AionMidiElementTarget(element),-1,'Invalid main owner rejected');
 }
 console.log('PASS: production main header/state learn and clear, nested-control/card/disabled exclusion: '+cases+' cases');
}

// A muted first snapshot renders UNM in the unchanged original markup.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const binding=source.split('\n').find(line=>line.includes("const mute=bind([...row.querySelectorAll('button')]"));assert(binding);
 for(let id=0;id<20;++id)for(const muted of [false,true]){
  const button={textContent:muted?'UNM':'MUTE'},row={querySelectorAll:()=>[button]};let called=0;
  vm.runInNewContext(binding,{row,i:id,bind:element=>{assert.equal(element,button,'Original MUTE/UNM must bind after reload');++called;return element;}});assert.equal(called,1);
 }
 console.log('PASS: original MUTE/UNM button binding on all 20 first-snapshot tracks');
}

// Audio snapshots must preserve the MIDI-owned MUTE outline while updating original colours.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8'),a=source.indexOf('rows.forEach((r,i)=>{'),b=source.indexOf('liveRows.forEach',a);assert(a>=0&&b>a);const paint=source.slice(a,b).split('\n').filter(line=>line.trim().startsWith('r.mute.style.')).join('\n');assert(paint);
 for(const muted of [false,true])for(const learning of [false,true]){
  const style={outline:learning?'2px solid #ff0':''};Object.defineProperty(style,'cssText',{set(value){for(const key of ['outline','background','color','borderColor'])this[key]='';for(const pair of value.split(';')){const [key,text]=pair.split(':');if(key)this[key==='border-color'?'borderColor':key]=text;}}});
  vm.runInNewContext(paint,{r:{mute:{style}},t:{muted}});assert.equal(style.outline,learning?'2px solid #ff0':'','Snapshot refresh retains MUTE Learn outline');assert.equal(style.background,muted?'#f00':'');assert.equal(style.color,muted?'#000':'');assert.equal(style.borderColor,muted?'#f00':'');
 }
 console.log('PASS: MUTE snapshot colours preserve MIDI Learn outline');
}

// Independent per-loop MUTE Learn reuses original main and LIVE buttons.
{
 const source=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8');let nodes={},requests=[],listener;
 const context={window:{},document:{getElementById:id=>nodes[id],addEventListener:(kind,fn)=>{assert.equal(kind,'contextmenu');listener=fn;}},send:r=>{requests.push({...r});return Promise.resolve({ok:true});},listDevices(){},notify:message=>assert.fail(message)};
 vm.createContext(context);vm.runInContext(source,context);
 for(let id=0;id<20;++id)assert.equal(context.window.AionMidiLearnTarget(`live_mm_mute_l_${id}`),73+id,'LIVE MUTE has its own discrete binding');
 for(const id of ['live_mm_mute_l_20','live_mm_mute_l_-1','live_mm_mute_d_0','live_mm_mute_in_0','live_mm_solo_l_0'])assert.equal(context.window.AionMidiLearnTarget(id),-1,'Unported mixer actions stay excluded');
 const a=source.indexOf("    document.addEventListener('contextmenu'"),b=source.indexOf('    const kbd=',a);assert(a>=0&&b>a);vm.runInContext(source.slice(a,b),context);let cases=0;
 for(let id=0;id<20;++id)for(const label of ['MUTE','UNM'])for(const child of [false,true])for(const shiftKey of [false,true])for(const disabled of [false,true]){
  const row={id:`loop-${id}`,querySelectorAll:()=>[button]},button={id:'',textContent:label,disabled,dataset:{nativeControl:'true'},style:{},closest:selector=>selector==='button'||selector.startsWith('button,')?button:selector==='[id^="loop-"]'?row:null};
  const target=child?{closest:selector=>button.closest(selector)}:button;requests=[];let prevented=false;
  listener({target,shiftKey,preventDefault(){prevented=true;}});assert.equal(prevented,!disabled);assert.deepEqual(requests,disabled?[]:[{action:shiftKey?'clear':'learn',target:73+id}]);++cases;
 }
 for(let id=0;id<20;++id)for(const shiftKey of [false,true])for(const disabled of [false,true]){
  requests=[];listener({target:{id:`live_mm_mute_l_${id}`,disabled},shiftKey,preventDefault(){}});assert.deepEqual(requests,disabled?[]:[{action:shiftKey?'clear':'learn',target:73+id}]);++cases;
 }
 for(const label of ['M','SOLO','MUTE FX']){const button={textContent:label,dataset:{nativeControl:'true'},closest:selector=>selector==='button'||selector.startsWith('button,')?button:selector==='[id^="loop-"]'?row:null},row={id:'loop-0',querySelectorAll:()=>[button]};requests=[];listener({target:button,preventDefault:()=>assert.fail('Unsupported action intercepted')});assert.deepEqual(requests,[]);}
 let views=0;
 for(let id=0;id<20;++id)for(const label of ['MUTE','UNM'])for(const kind of [0,1,2,3])for(const number of [0,64,127])for(const channel of [0,1,16])for(const learning of [false,true]){
  nodes={};const buttons=[];for(let i=0;i<20;++i){const main={textContent:label,dataset:{nativeControl:'true'},style:{}},live={style:{}};buttons.push([main,live]);nodes[`loop-${i}`]={querySelectorAll:()=>[main]};nodes[`live_mm_mute_l_${i}`]=live;}
  const midi={learnTarget:learning?73+id:-1,bindings:new Array(93).fill(0)};midi.bindings[73+id]=kind?kind|(number<<2)|(channel<<9):0;const before=JSON.stringify(midi);context.window.AionMidiMuteStatus(midi,context.document);
  for(let i=0;i<20;++i){const [main,live]=buttons[i];assert.equal(main.title,live.title);assert.equal(main.style.outline,live.style.outline);assert.equal(!!main.style.outline,learning&&i===id);if(i===id&&kind)assert(main.title.includes(['','NOTE','CC','PC'][kind]+' '+number));}
  assert.equal(JSON.stringify(midi),before,'MUTE presentation does not mutate bindings');++views;
 }
 console.log(`PASS: MUTE Learn ${cases} actual context dispatch / ${views} immutable shared main/LIVE status cases`);
}


// Compare the production volume readout with the unchanged complete setter.
{
 const source=fs.readFileSync(path.join(root,'resources/ui/Modules/loopTracks.js'),'utf8');
 const start=source.indexOf('    static setLoopVolume('),end=source.indexOf('\n    }',start)+6;assert(start>=0);
 const state={loops:Array.from({length:20},()=>({volume:1,graph:null}))};let expected,actual;
 const document={activeElement:null,getElementById:id=>id.startsWith('loop-vol-display-')?expected:null};
 const oracle={state,document,window:{}};vm.createContext(oracle);
 vm.runInContext(`class UIManager{${source.slice(start,end)}};globalThis.setVolume=(id,value)=>UIManager.setLoopVolume(id,value);`,oracle);
 const line=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').split('\n').find(line=>line.includes('loop-vol-display-')&&line.includes('textContent='));assert(line);
 const native={r:{row:{querySelector:()=>actual}},t:{volume:1},i:0};vm.createContext(native);
 let cases=0;
 for(let i=0;i<20;++i)for(const volume of [-0,...Array.from({length:201},(_,v)=>v/100),1e-12]){
  expected={textContent:''};actual={textContent:''};native.i=i;native.t.volume=volume;
  oracle.setVolume(i,String(volume));vm.runInContext(line,native);
  assert.equal(actual.textContent,expected.textContent,'Original volume readout '+JSON.stringify({i,volume}));++cases;
 }
 console.log(`PASS: ${cases} unchanged original volume readouts, silence units and full 0..2 range`);
}

{
 const line=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8').split('\n').find(l=>l.includes('r.normalize.disabled='));assert(line);
 for(const state of ['empty','queued','playing','stopped','stopping','finalizing'])for(const ready of [false,true])for(const busy of [false,true]){
  const t={state,length:state==='empty'?0:512,queuedSourceReady:ready},r={normalize:{}},snapshot={tracks:[t,...(busy?[{state:'recording'}]:[])]};
  const c={t,r,snapshot,active:true};vm.createContext(c);vm.runInContext(line,c);
  assert.equal(r.normalize.disabled,busy||!['playing','stopped','queued','stopping'].includes(state),'NORM readiness follows the actual native source and worker/capture gate');
 }
 console.log('PASS: NORM enabled before/after queued graph birth, blocked during worker/capture');
}

{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const start=source.indexOf('        const restoreHistory=');const end=source.indexOf('        const multiply=',start);assert(start>=0&&end>start);
 for(const state of ['empty','queued','playing','stopped','stopping','finalizing'])for(const ready of [false,true])for(const stopPending of [false,true])for(const count of [0,1])for(const redo of [false,true])for(const global of [false,true]){
  let action;const t={state,stopPending,queuedSourceReady:ready,undoCount:count,redoCount:count};
  const wait=Symbol('wait'),c={window:{AionCommandQueue:{wait}},snapshot:{tracks:[t],nextUndo:0,nextRedo:0},scheduler:{enqueue:resolver=>{action=resolver();}}};vm.createContext(c);
  vm.runInContext(source.slice(start,end)+'restoreHistory('+redo+','+(global?'null':'0')+');',c);
  const enabled=count>0&&['playing','stopped','stopping','queued'].includes(state);
  if(state==='finalizing')assert.equal(action,wait,'Accepted history gesture waits without a premature depth decision');
  else assert.equal(!!action,enabled,'Shared local/global history dispatch guard');
  const lines=source.split('\n').filter(l=>l.includes('r.undo.disabled=')||l.includes('r.redo.disabled='));assert.equal(lines.length,2);
  const r={undo:{},redo:{}};const ui={r,t,active:true};vm.createContext(ui);vm.runInContext(lines.join('\n'),ui);
  assert.equal(r.undo.disabled,!enabled);assert.equal(r.redo.disabled,!enabled);
  const line=source.split('\n').find(l=>l.includes('const historyAvailable='));assert(line);const toolbar={snapshot:{tracks:[t]},available:false};vm.createContext(toolbar);vm.runInContext(line+'globalThis.available=historyAvailable(0);',toolbar);assert.equal(toolbar.available,['playing','stopped','stopping','queued'].includes(state),'Global toolbar matches shared history state eligibility');
 }
 console.log('PASS: local/global history dispatch and original controls enabled before/after queued graph birth, including pending stops');
}

// Queued MULT shares one action for pre-birth doubling and constructed-source input capture.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const start=source.indexOf('const multiply=id=>scheduler.enqueue('),end=source.indexOf('const merge=',start);
 assert(start>=0&&end>start);let cases=0;
 for(const state of ['empty','armed','recording','queued','playing','stopped','stopping','finalizing','multiplying','overdubbing','substituting'])for(const ready of [false,true])for(const stopPending of [false,true])for(const length of [0,512])for(const inputAvailable of [false,true]){
  let action;const t={state,queuedSourceReady:ready,stopPending,length};const snapshot={tracks:[t],inputAvailable};
  const wait=Symbol('wait'),c={window:{AionCommandQueue:{wait}},snapshot,scheduler:{enqueue:resolver=>{action=resolver();}}};vm.createContext(c);vm.runInContext(source.slice(start,end)+'multiply(0);',c);
  const enabled=length>0&&['playing','stopped','stopping','multiplying','queued'].includes(state);
  if(state==='finalizing')assert.equal(action,wait,'Accepted MULT waits for committed PCM');
  else assert.equal(!!action,enabled,'MULT shared dispatch guard');
  const line=source.split('\n').find(l=>l.includes('r.mult.disabled='));assert(line);const r={mult:{}};
  const ui={r,t,i:0,active:true,snapshot};vm.createContext(ui);vm.runInContext(line,ui);assert.equal(r.mult.disabled,!enabled,'Original MULT control eligibility');cases++;
 }
 console.log('PASS: '+cases+' shared MULT dispatch/control states including stopping, queued pre-birth, constructed-source input/no-input, pending STOP and empty exclusion');
}

// Original RTRG starts an unborn/stopping graph immediately and retains the
// shared finalization wait, without enabling capture or empty-track commands.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8'),line=source.split('\n').find(l=>l.includes('r.retrigger.disabled='));assert(line);let cases=0;
 for(const state of ['empty','armed','recording','queued','playing','stopped','stopping','finalizing','multiplying','overdubbing','substituting'])for(const active of [false,true])for(const length of [0,512])for(const queuedSourceReady of [false,true]){
  const r={retrigger:{}},editing=['armed','recording','overdubbing','substituting','multiplying','finalizing'].includes(state);vm.runInNewContext(line,{r,t:{state,length,queuedSourceReady},active,editing});assert.equal(r.retrigger.disabled,!active||!length||editing);++cases;
 }
 console.log('PASS: '+cases+' actual RTRG control states, including unborn queues and scheduled STOP, with capture/worker/empty guards');
}

// An accepted edit gesture must survive a preceding edit's worker commit.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const start=source.indexOf('        const restoreHistory='),end=source.indexOf('        const merge=',start);
 assert(start>=0&&end>start);
 for(const kind of ['undo','redo','undoGlobal','redoGlobal','multiply']){
  let resolver;const wait=Symbol('wait'),track={state:'finalizing',length:512,undoCount:1,redoCount:1};
  const c={window:{AionCommandQueue:{wait}},snapshot:{tracks:[track],nextUndo:0,nextRedo:0,inputAvailable:false},scheduler:{enqueue:r=>{resolver=r;}}};vm.createContext(c);
  const call=kind==='multiply'?'multiply(0)':`restoreHistory(${kind.startsWith('redo')},${kind.endsWith('Global')?'null':'0'})`;
  vm.runInContext(source.slice(start,end)+call+';',c);
  assert.equal(resolver(),wait,'Accepted '+kind+' must remain pending while its preceding edit commits');
  track.state='stopped';assert.equal(resolver().action,kind,'Resumed '+kind+' resolves current history/PCM');
 }
 console.log('PASS: accepted local/global history and MULT gestures wait for their preceding edit');
}

// Run the real source-control resolver through its FIFO, including cancellation.
(async()=>{
 const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const native={window:{},snapshot:{tracks:Array.from({length:20},()=>({state:'playing'}))},calls:[],Date};vm.createContext(native);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 native.scheduler=new native.window.AionCommandQueue({ready:()=>true,run:async c=>native.calls.push(c),notify:m=>{throw Error(m);}});
 const line=code.split('\n').find(l=>l.includes('const command=(action,track,value=0)'));assert(line);
 vm.runInContext(line+'globalThis.sendControl=command;',native);
 for(const action of ['applyStart','quantizeStart','nudgeStart','retrigger','normalize'])for(const id of [0,19]){
  native.snapshot.tracks[id].state='finalizing';const before=native.calls.length;native.sendControl(action,id,action==='nudgeStart'?-1:0);
  await native.scheduler.pump();assert.equal(native.calls.length,before,'Finalizing source gesture is retained, not dispatched/lost: '+action);
  native.snapshot.tracks[id].state='playing';await native.scheduler.pump();assert.equal(native.calls.length,before+1);assert.equal(native.calls.at(-1).action,action);assert.equal(native.calls.at(-1).track,id);
 }
 native.snapshot.tracks[0].state='finalizing';native.sendControl('applyStart',0);native.sendControl('clear',0);await native.scheduler.pump();
 assert.equal(native.calls.at(-1).action,'clear');assert(!native.scheduler.items.some(i=>i.track===0),'DEL supersedes finalization-waiting Apply');
 for(const action of ['startDelay','reverse','volume','feedback','pan','mute','solo','stopImmediate','stopAll'])assert.equal(native.window.AionLoopControlWait(native.snapshot,action,0),false,'Immediate metadata/mixer/cancellation path '+action);
 const begin=code.indexOf('        const speedCommand='),end=code.indexOf('        const halfSpeed=',begin);
 native.document={getElementById:()=>null};native.snapshot.syncMode=0;vm.runInContext(code.slice(begin,end)+'globalThis.speed=speedCommand;',native);
 assert.equal(native.speed(0,.5),native.window.AionCommandQueue.wait,'Half/reset/speed waits through finalization');
 native.snapshot.tracks[0].state='playing';assert.equal(native.speed(0,.5).value,.5);
 const from=code.indexOf('        const restoreHistory='),to=code.indexOf('        const merge=',from);
 vm.runInContext(code.slice(from,to)+'globalThis.history=restoreHistory;globalThis.mult=multiply;',native);
 for(const kind of ['undo','redo','undoGlobal','redoGlobal','multiply'])for(const id of [0,19]){
  native.snapshot.tracks[id]={state:'finalizing',length:512,undoCount:0,redoCount:0};native.snapshot.nextUndo=native.snapshot.nextRedo=-1;
  const before=native.calls.length;
  if(kind==='multiply')native.mult(id);else native.history(kind.startsWith('redo'),kind.endsWith('Global')?null:id);
  await native.scheduler.pump();assert.equal(native.calls.length,before,'No premature history-depth/PCM decision: '+kind);
  Object.assign(native.snapshot.tracks[id],{state:'stopped',undoCount:1,redoCount:1});native.snapshot.nextUndo=native.snapshot.nextRedo=id;
  await native.scheduler.pump();assert.equal(native.calls.length,before+1);assert.equal(native.calls.at(-1).action,kind);
 }
 native.snapshot.tracks[0].state='finalizing';native.mult(0);native.sendControl('clear',0);await native.scheduler.pump();assert.equal(native.calls.at(-1).action,'clear');assert.equal(native.scheduler.items.length,0,'DEL cancels deferred MULT');
 native.history(false,null);native.scheduler.enqueue(()=>({action:'stopAll',track:0}),{stop:true});await native.scheduler.pump();assert.equal(native.calls.at(-1).action,'stopAll');assert.equal(native.scheduler.items.length,0,'Panic cancels deferred global history');
 console.log('PASS: actual source/history/MULT FIFO waits/resumes once, latest history target/depth, speed guard, immediate mixer and DEL/panic supersession');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Original GO is usable during queued destination playback, including before
// source birth; capture/worker/conflicting source selection remains guarded.
{
 const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const line=code.split('\n').find(l=>l.includes('r.mergeGo.disabled='));assert(line);
 for(const state of ['empty','queued','playing','stopped','stopping','finalizing','recording'])for(const active of [false,true])for(const busy of [false,true])for(const selected of ['', '1','0']){
  const r={mergeGo:{},mergeSource:{value:selected}},scope={r,t:{state},active,mergeBusy:busy,sources:[1]};vm.runInNewContext(line,scope);
  assert.equal(r.mergeGo.disabled,!active||busy||!['empty','queued','playing','stopped','stopping'].includes(state)||selected!=='1');
 }
 console.log('PASS: original MERGE GO eligibility includes queued destination and retains source/busy guards');
}
{
 const scope={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),scope);
 const names=['lcFreq','lsFreq','lsGain',...Array.from({length:6},(_,i)=>[`p${i+1}Freq`,`p${i+1}Gain`,`p${i+1}Q`]).flat(),'hsFreq','hsGain','hcFreq'];
 names.forEach((name,i)=>{const id='eq'+name[0].toUpperCase()+name.slice(1);assert.equal(scope.window.AionMidiSliderTarget(id),93+i);assert.equal(scope.window.AionMidiElementTarget({id}),93+i);});
 assert.equal(scope.window.AionMidiSliderTarget('native-eq-enabled'),-1);assert.equal(scope.window.AionMidiSliderTarget('eqUnknown'),-1);
 console.log('PASS: all 24 EQ ranges use append-only continuous targets; unported/checkbox controls stay unmapped');
 const comp=['threshold','ratio','knee','attack','release','gain','mix'];
 comp.forEach((name,i)=>{const id='compressor'+name[0].toUpperCase()+name.slice(1);assert.equal(scope.window.AionMidiSliderTarget(id),117+i);assert.equal(scope.window.AionMidiElementTarget({id}),117+i);});
 assert.equal(scope.window.AionMidiSliderTarget('native-compressor-enabled'),-1);
 assert.equal(scope.window.AionMidiSliderTarget('compressorUnknown'),-1);
 const arp=['time','repetitions','mix','amplitude','range','humanize','scale','panSpeed','panDepth'];
 arp.forEach((name,i)=>assert.equal(scope.window.AionMidiSliderTarget('arpDelay'+name[0].toUpperCase()+name.slice(1)),124+i));
 assert.equal(scope.window.AionMidiSliderTarget('arpDelaySync'),-1);assert.equal(scope.window.AionMidiSliderTarget('arpDelayStay'),-1);
 console.log('PASS: compressor 117..123 and Arp 124..132 slider IDs preserve existing targets; Arp flags stay unmapped');
 const delay=['time','repetitions','damp','mix','panSpeed','panDepth'];
 delay.forEach((name,i)=>assert.equal(scope.window.AionMidiSliderTarget('delay'+name[0].toUpperCase()+name.slice(1)),147+i));
 for(const id of ['delaySync','native-delay-enabled','native-delay-mode','native-delay-count'])assert.equal(scope.window.AionMidiSliderTarget(id),-1);
 console.log('PASS: Delay continuous targets 147..152 append without reassigning IDs; Sync/bypass/repeat selectors stay unmapped');
 const reverbNames=['volume','mix','damp','predelay','duration','decay'];
 reverbNames.forEach((name,i)=>assert.equal(scope.window.AionMidiSliderTarget('reverb'+name[0].toUpperCase()+name.slice(1)),153+i));
 for(const id of ['reverbDuration','reverbDecay'])assert(scope.window.AionMidiSliderTarget(id)>=157);
 console.log('PASS: Reverb live and shape controls occupy 153..158 without reassigning Delay IDs');
}

// B / Reverb panel: actual production controls, native command mapping and row
// ownership. No MIDI Learn, WebAudio or second audio owner is added.
{
 const dom=(()=>{
  const byId=new Map(),handlers={};
  const create=tag=>{
   const el={tagName:String(tag).toUpperCase(),children:[],style:{},dataset:{},listeners:{},id:'',className:'',textContent:'',value:'',checked:false,disabled:false,title:'',type:'',htmlFor:'',min:'',max:'',step:'',
    append(...nodes){for(const node of nodes){node.parentNode=el;el.children.push(node);}},
    appendChild(node){el.append(node);return node;},
    addEventListener(type,fn){(el.listeners[type]??=[]).push(fn);},
    removeEventListener(type,fn){el.listeners[type]=(el.listeners[type]||[]).filter(f=>f!==fn);},
    setAttribute(name,value){el[name]=String(value);},
    getAttribute(name){return el[name]??null;},
    querySelector(){return null;},
    scrollIntoView(){},
    getBoundingClientRect(){return {height:0,width:0};}
   };
   return el;
  };
  const doc={activeElement:null,createElement:create,createTextNode:text=>({nodeType:3,textContent:String(text)}),getElementById:id=>byId.get(id)||null,querySelector:()=>null};
  const container=create('div');container.id='fx-controls-container';byId.set('fx-controls-container',container);
  const win={addEventListener(type,fn){(handlers[type]??=[]).push(fn);}};
  return {doc,win,container,handlers};
 })();
 const scope={window:dom.win,document:dom.doc};vm.createContext(scope);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),scope);
 vm.runInContext(fs.readFileSync(path.join(root,'resources/native/reverb.js'),'utf8'),scope);
 const commands=[];let track=0;const selections=[];
 const settings=(values={},enabled=false,preset='')=>({enabled,room:'studio',preset,values:{volume:1,mix:.15,duration:1.2,decay:1.8,damp:20000,predelay:0,...values}});
 let snapshot={audioReady:true,generation:1,tracks:[{reverb:settings()}]};
 const setSnapshot=(values,options={})=>{snapshot={audioReady:options.audioReady!==false,generation:1,tracks:[{reverb:settings(values,!!options.enabled,options.preset||'')}]};};
 const ui=scope.window.AionReverbUI({current:()=>snapshot,equalizer:{selectedTrack:()=>track,select:id=>{track=id;selections.push(id);}},enqueue:(target,command,key)=>commands.push({target,command,key})});
 assert.equal(dom.container.children.length,1,'B panel is created once');
 const panel=dom.container.children[0];assert.equal(panel.id,'native-reverb-panel');
 const nodes=[];const walk=node=>{if(node.id)nodes.push(node);for(const child of node.children||[])walk(child);};walk(panel);
 const byId=id=>nodes.find(node=>node.id===id);
 const fire=(element,type,event={})=>{for(const fn of element.listeners[type]||[])fn({stopPropagation(){},...event});};
 const preset=byId('sel_reverb'),enabled=byId('native-reverb-enabled'),reset=byId('native-reverb-reset'),title=byId('native-reverb-title');
 assert(preset&&enabled&&reset&&title);
 const names=['-- Select --','small','studio','medium','large','hall','plate','bright-plate','spring','cathedral','washed-out','tight-drum','ambient-cloud','dark-cave','dub-space','vocal-room','garage','shimmer-hall'];
 assert.deepEqual(preset.children.map(option=>option.textContent),names,'Original 17 preset names and catalogue order');
 for(const [name,id,min,max,step] of [['volume','reverbVolume',.1,3,.01],['mix','reverbMix',0,1,.01],['duration','reverbDuration',.1,5,.1],['decay','reverbDecay',.1,5,.1],['damp','reverbDamp',500,20000,100],['predelay','reverbPredelay',0,.25,.005]]){
  const input=byId(id);assert(input,'missing original control '+id);assert.equal(Number(input.min),min);assert.equal(Number(input.max),max);assert.equal(Number(input.step),step);assert.equal(input.disabled,true,'created disabled before first snapshot');
 }
 const volume=byId('reverbVolume'),mix=byId('reverbMix');
 ui.update();
 assert.equal(title.textContent,'Loop 1 — CONV. REVERB (B)');
 assert.equal(enabled.checked,false);assert.equal(preset.value,'');assert.equal(volume.value,1);assert.equal(byId('reverbVolumeVal').textContent,'1.00');assert.equal(volume.disabled,false);
 setSnapshot({volume:1.3,mix:.65,duration:3.5,decay:2,damp:8000,predelay:.05}, {enabled:true,preset:'shimmer-hall'});ui.update();
 assert.equal(enabled.checked,true);assert.equal(preset.value,'shimmer-hall');assert.equal(byId('reverbDamp').value,8000);assert.equal(byId('reverbPredelayVal').textContent,'0.05');
 setSnapshot({}, {audioReady:false});ui.update();assert.equal(volume.disabled,true);assert.equal(preset.disabled,true);assert.equal(enabled.disabled,true);assert.equal(reset.disabled,true);
 setSnapshot();ui.update();assert.equal(volume.disabled,false);
 const lastCommand=()=>{const entry=commands.at(-1);return {target:entry.target,key:entry.key,action:entry.command.action,preset:entry.command.preset,parameter:entry.command.parameter,value:entry.command.value};};
 preset.value='bright-plate';fire(preset,'change');assert.deepEqual(lastCommand(),{target:0,key:undefined,action:'preset',preset:'bright-plate',parameter:undefined,value:undefined});assert.equal(commands.at(-1).command.engine,'convolution','preset includes its displayed family');
 fire(enabled,'change');assert.deepEqual(lastCommand(),{target:0,key:undefined,action:'toggle',preset:undefined,parameter:undefined,value:undefined});
 fire(reset,'click');assert.deepEqual(lastCommand(),{target:0,key:undefined,action:'reset',preset:undefined,parameter:undefined,value:undefined});
 volume.value='0.65';fire(volume,'input');assert.deepEqual(lastCommand(),{target:0,key:'reverb:volume',action:'set',preset:undefined,parameter:'volume',value:.65});
 fire(mix,'dblclick');assert.deepEqual(lastCommand(),{target:0,key:'reverb:mix',action:'set',preset:undefined,parameter:'mix',value:.15});
 // An unbound focused slider is protected; a learned one follows authoritative
 // native values, and an active drag/key gesture owns the control until release.
 setSnapshot({volume:.8});snapshot.midi={bindings:[]};ui.update();dom.doc.activeElement=volume;
 setSnapshot({volume:.85});snapshot.midi={bindings:[]};ui.update();assert.equal(volume.value,.8,'focused unbound slider keeps the user value');
 setSnapshot({volume:.85});snapshot.midi={bindings:[]};snapshot.midi.bindings[153]=0x0201;ui.update();assert.equal(volume.value,.85,'focused learned slider follows native value');
 fire(volume,'pointerdown',{button:0,pointerId:7});setSnapshot({volume:.9});snapshot.midi={bindings:[]};snapshot.midi.bindings[153]=0x0201;ui.update();assert.equal(volume.value,.85,'active drag keeps the user value');
 for(const fn of dom.handlers.pointerup||[])fn({pointerId:7});ui.update();assert.equal(volume.value,.9,'release follows the native value');
 dom.doc.activeElement=null;
 const toggle=dom.doc.createElement('input');toggle.id='loop-0-reverb';
 const label=dom.doc.createElement('span');label.textContent='revB';toggle.nextElementSibling=label;
 const row={querySelector:selector=>selector==='input[id$="-0-reverb"]'?toggle:null};
 ui.bindRow(row,0);
 assert.equal(toggle.disabled,false);assert.equal(toggle.dataset.nativeControl,'true');
 track=5;fire(toggle,'change');assert.equal(track,0);assert.equal(selections.at(-1),0);assert.deepEqual(lastCommand(),{target:0,key:undefined,action:'toggle',preset:undefined,parameter:undefined,value:undefined});
 track=5;fire(label,'click');assert.equal(track,0);
 setSnapshot({}, {enabled:true});ui.update();assert.equal(toggle.checked,true,'row toggle reflects the authoritative enabled flag');
 setSnapshot({}, {audioReady:false});ui.update();assert.equal(toggle.disabled,true);
 setSnapshot({});ui.update();assert.equal(volume.disabled,false);
 for(const fn of dom.handlers.pagehide||[])fn({});
 setSnapshot({}, {audioReady:false});ui.update();assert.equal(volume.disabled,false,'closed editor stops updating controls');
 console.log('PASS: actual B panel controls/ranges/presets/display, native set-pose-reset commands, focused/drag ownership, row toggle, readiness and editor close');
}

// Production reverb receipt policy: a newer controller outcome cannot resolve
// this edit, and pending/readiness/expiry/generation fences stay intact.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const from=source.indexOf('                if(pending) {');
 const to=source.indexOf('                refresh();scheduler.pump();',from);
 assert(from>=0&&to>from,'Locate the production pending-result policy');
 const policy=source.slice(from,to);let cases=0;
 const run=({generation=7,id=40,requestId=40,pendingState=true,ready=false,last=40,now=0}={})=>{
  const calls=[],context={pending:{id,generation:7,deadline:100,reverbTrack:0,resolve:()=>calls.push('success'),reject:error=>calls.push(error.message)},
   reply:{generation,lastRequestId:last,rejected:false,tracks:[{reverbRequestId:requestId,reverbPending:pendingState,reverbReady:ready}]},Date:{now:()=>now},error:''};
  vm.runInNewContext(policy,context);++cases;return {calls,context};
 };
 let result=run({generation:8});assert.deepEqual(result.calls,['Audio configuration changed']);
 result=run({requestId:41});assert.match(result.calls[0],/superseded/);assert.equal(result.context.pending,null);
 result=run({now:100});assert.deepEqual(result.calls,[]);assert(result.context.pending);assert.equal(result.context.error,'');
 result=run({now:101});assert.deepEqual(result.calls,[]);assert.match(result.context.error,/still preparing/);assert(result.context.pending);
 result=run({last:99});assert.deepEqual(result.calls,[]);assert(result.context.pending,'Later controller request cannot supersede an outstanding Reverb receipt');
 result=run({pendingState:false,ready:true});assert.deepEqual(result.calls,['success']);assert.equal(result.context.pending,null);
 result=run({pendingState:false,ready:false});assert.match(result.calls[0],/failed, was busy or cancelled/);assert.equal(result.context.pending,null);
 console.log(`PASS: production Reverb receipt policy across ${cases} generation/superseded/pending/expiry/later-controller/ready/failed cases`);
}

// Production send path: early return/rejection must not leave a receipt waiter.
(async()=>{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const from=source.indexOf('        async function sendReverb('),to=source.indexOf('        async function sendArp(',from);assert(from>=0&&to>from);
 for(const outcome of ['disabled','transport','rejected','receipt-error','success']){
  const request={action:'set',parameter:'mix',value:.2};
  const context={enabled:()=>outcome!=='disabled',snapshot:{generation:7},error:'',pending:null,rpc:async()=>{if(outcome==='transport')throw Error('transport');return {ok:outcome!=='rejected',error:'rejected',requestId:777};}};
  const send=vm.runInNewContext(source.slice(from,to)+'\nsendReverb',context);
  const result=send(3,request).then(()=>null,error=>error);
  if(outcome==='receipt-error'||outcome==='success'){
   for(let n=0;n<10&&!context.pending;++n)await Promise.resolve();assert(context.pending,'production Reverb receipt wait established');
   assert.equal(context.pending.id,777);assert.equal(context.pending.reverbTrack,3);assert.equal(context.pending.generation,7);
   if(outcome==='success')context.pending.resolve();else context.pending.reject(Error('receipt-error'));
  }
  const error=await result;if(['transport','rejected','receipt-error'].includes(outcome))assert.equal(error?.message,outcome);else assert.equal(error,null);
 }
 console.log('PASS: production Reverb send carries the exact receipt and never strands it on disabled audio, transport rejection, native rejection, receipt success or error');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Embedded wiring stays present; the tagged bridge carries exact reverb values.
{
 const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const web=fs.readFileSync(path.join(root,'source/ui/WebEditor.cpp'),'utf8');
 const cmake=fs.readFileSync(path.join(root,'CMakeLists.txt'),'utf8');
 const bridge=fs.readFileSync(path.join(root,'resources/native/bridge.js'),'utf8');
 assert(looper.includes('const reverb=window.AionReverbUI('));
 assert.equal((looper.match(/reverb\.bindRow\(row,i\)/g)||[]).length,2,'Main and LIVE rows bind the B toggle');
 assert(looper.includes('reverb.update();'));
 assert(looper.includes("operation:'reverb'"));
 assert(looper.includes('reverbTrack:track'));
 assert(looper.includes('snapshot.tracks[track].reverbBusy?window.AionCommandQueue.wait'));
 assert(cmake.includes('resources/native/reverb.js'));
 assert(web.includes('AionUi::reverb_js'));
 // Adapters are injected as separate JUCE user scripts. Check the actual
 // registration order rather than the obsolete bundled-script name list.
 const injected=[...web.matchAll(/\.withUserScript\(juce::String::fromUTF8\(AionUi::(\w+)_js,/g)].map(match=>match[1]);
 for(const name of ['arp','delay','reverb'])assert.equal(injected.filter(script=>script===name).length,1,`${name} injected exactly once`);
 assert(injected.indexOf('arp')<injected.indexOf('delay')&&injected.indexOf('delay')<injected.indexOf('reverb'),'effect adapter registration order');
 assert(injected.includes('looper')&&injected.indexOf('reverb')<injected.indexOf('looper'),'reverb loaded before looper');
 assert(bridge.includes("['arp','delay','reverb','dusk','zigZ','griz']"));
 console.log('PASS: B adapter is embedded, loaded before the looper, wired to main/LIVE rows and shipped with exact tagged reverb JSON');
}
{
 const midi=fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8');const context={window:{}};vm.runInNewContext(midi,context);
 for(const [p,key]of ['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'].entries())assert.equal(context.window.AionMidiSliderTarget('dusk'+key[0].toUpperCase()+key.slice(1)),159+p);
 console.log('PASS: K sliders append 159..166 without changing earlier MIDI IDs');
}

// Native INPUT strip controls and meters: production bridge request shapes and
// production snapshot/update logic, including focused-slider ownership.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 for(const id of ['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan',
  'native-input-mute','native-input-solo','native-monitor-level','native-input-meter',
  'native-input-capture-indicator','native-input-capture-warning','native-input-fx-slot','native-input-eq-reset-flat','native-input-eq-clear-slot','native-input-compressor-enabled','native-input-compressor-preset','native-input-delay-enabled','native-input-delay-preset','native-input-delay-sync','native-input-drive-enabled','native-input-drive-preset','native-input-reverb-enabled','native-input-reverb-preset','native-input-dusk-enabled','native-input-dusk-preset','native-input-fx-preset','native-input-fx-preset-name','native-input-fx-preset-save','native-input-fx-preset-rename','native-input-fx-preset-duplicate','native-input-fx-preset-move-up','native-input-fx-preset-move-down','native-input-fx-preset-delete'])
  assert(source.includes(`id="${id}"`),'input strip markup control '+id);
 assert(source.includes('<option value="wet">WET</option><option value="dry">DRY</option></select></label>'),
  'loop capture selector exposes WET/DRY');
 assert(source.includes('<select id="native-input-fx-slot" aria-label="Input FX slot"><option value="0">FX 1</option><option value="1">FX 2</option><option value="2">FX 3</option><option value="3">FX 4</option></select>'),
  'input FX slot selector exposes the four stable placements');
 assert(source.includes('<button id="native-input-eq-reset-flat" type="button" class="small" aria-label="Reset selected input EQ slot to flat defaults">RESET FLAT</button>'),
  'input EQ reset-flat action exposes its stable button, label and description');
 assert(source.includes('<button id="native-input-eq-clear-slot" type="button" class="small" aria-label="Clear selected input FX slot to empty">CLEAR SLOT</button>'),
  'input FX clear-slot action exposes its stable button, label and description');
 const inputEqParamIds=['lcFreq','lsFreq','lsGain','p1Freq','p1Gain','p1Q','p2Freq','p2Gain','p2Q','p3Freq','p3Gain','p3Q','p4Freq','p4Gain','p4Q','p5Freq','p5Gain','p5Q','p6Freq','p6Gain','p6Q','hsFreq','hsGain','hcFreq'];
 for(const name of inputEqParamIds){
  assert(source.includes(`id="native-input-eq-${name}"`),'input strip exposes native EQ parameter '+name);
  assert(source.includes(`id="native-input-eq-${name}-value"`),'input strip displays native EQ parameter '+name);
 }
 assert(source.includes("const inputEqNames=['lcFreq','lsFreq','lsGain','p1Freq','p1Gain','p1Q','p2Freq','p2Gain','p2Q','p3Freq','p3Gain','p3Q','p4Freq','p4Gain','p4Q','p5Freq','p5Gain','p5Q','p6Freq','p6Gain','p6Q','hsFreq','hsGain','hcFreq'];"),
  'input strip binds all 24 native EQ parameters in stable order');
 const inputCompressorParamIds=['threshold','ratio','knee','attack','release','gain','mix'];
 for(const name of inputCompressorParamIds){
  assert(source.includes(`id="native-input-compressor-${name}"`),'input strip exposes native Compressor parameter '+name);
  assert(source.includes(`id="native-input-compressor-${name}-value"`),'input strip displays native Compressor parameter '+name);
 }
 assert(source.includes("const inputCompressorNames=['threshold','ratio','knee','attack','release','gain','mix'];"),
  'input strip binds all 7 native Compressor parameters in stable order');
 assert(source.includes('<select id="native-input-compressor-preset" aria-label="Input Compressor preset"><option value="">-- CUSTOM --</option><option value="default">default</option>'),
  'input compressor preset selector exposes the native preset list');
 const inputDelayParamIds=['time','repetitions','damp','mix','panSpeed','panDepth'];
 for(const name of inputDelayParamIds){
  assert(source.includes(`id="native-input-delay-${name}"`),'input strip exposes native Delay parameter '+name);
  assert(source.includes(`id="native-input-delay-${name}-value"`),'input strip displays native Delay parameter '+name);
 }
 assert(source.includes("const inputDelayNames=['time','repetitions','damp','mix','panSpeed','panDepth'];"),
  'input strip binds all 6 native Delay sliders in stable order');
 assert(source.includes('id="native-input-delay-sync"'),'input strip exposes native Delay sync control');
 assert(source.includes('<select id="native-input-delay-preset" aria-label="Input Delay preset"><option value="">-- CUSTOM --</option><option value="default">default</option>'),
  'input Delay preset selector exposes the native preset list');
 const inputDriveParamIds=['amount','shape','tone','volume','mix'];
 for(const name of inputDriveParamIds){
  assert(source.includes(`id="native-input-drive-${name}"`),'input strip exposes native Drive parameter '+name);
  assert(source.includes(`id="native-input-drive-${name}-value"`),'input strip displays native Drive parameter '+name);
 }
 assert(source.includes("const inputDriveNames=['amount','shape','tone','volume','mix'];"),
  'input strip binds all 5 native Drive sliders in stable order');
 assert(source.includes('<select id="native-input-drive-preset" aria-label="Input Drive preset"><option value="">-- CUSTOM --</option><option value="default">default</option>'),
  'input Drive preset selector exposes the native preset list');
 const inputReverbParamIds=['volume','mix','duration','decay','damp','predelay'];
 for(const name of inputReverbParamIds){
  assert(source.includes(`id="native-input-reverb-${name}"`),'input strip exposes native Reverb parameter '+name);
  assert(source.includes(`id="native-input-reverb-${name}-value"`),'input strip displays native Reverb parameter '+name);
 }
 assert(source.includes("const inputReverbNames=['volume','mix','duration','decay','damp','predelay'];"),
  'input strip binds all 6 native Reverb sliders in stable order');
 assert(source.includes('<select id="native-input-reverb-preset" aria-label="Input Reverb preset"><option value="">-- CUSTOM --</option><option value="small">small</option>'),
  'input Reverb preset selector exposes the native convolution preset list');
 const inputDuskParamIds=['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];
 for(const name of inputDuskParamIds){
  assert(source.includes(`id="native-input-dusk-${name}"`),'input strip exposes native Dusk parameter '+name);
  assert(source.includes(`id="native-input-dusk-${name}-value"`),'input strip displays native Dusk parameter '+name);
 }
 assert(source.includes("const inputDuskNames=['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];"),
  'input strip binds all 8 native Dusk sliders in stable order');
 assert(source.includes('<select id="native-input-dusk-preset" aria-label="Input Dusk preset"><option value="">-- CUSTOM --</option><option value="default">default</option>'),
  'input Dusk preset selector exposes the frozen native preset list');
 assert(source.includes("recordMeterLine.id='native-rec-meter'"),
  'record meter element has stable id');
 assert(source.includes('[master,monitor,inputSource,inputLoopTap,inputTrim,inputFader,inputPan,inputMute,inputSolo,monitorLevel,autoPlay,metroButton,metroVolume,inputEqEnabled,inputEqReset,inputEqClear,inputCompressorEnabled,inputCompressorPreset,inputDelayEnabled,inputDelayPreset,inputDelaySync,inputDriveEnabled,inputDrivePreset,inputReverbEnabled,inputReverbPreset,inputDuskEnabled,inputDuskPreset,inputFxSlotSelect,...Object.values(inputEqControls),...Object.values(inputCompressorControls),...Object.values(inputDelayControls),...Object.values(inputDriveControls),...Object.values(inputReverbControls),...Object.values(inputDuskControls),inputFxPresetSelect,inputFxPresetName,inputFxPresetSave,inputFxPresetRename,inputFxPresetDuplicate,inputFxPresetMoveUp,inputFxPresetMoveDown,inputFxPresetDelete].forEach(enable)'),
  'input strip controls including clear action and compressor/delay/drive/reverb/dusk controls enable with accepted audio readiness');
 assert(source.includes("inputLoopTap.addEventListener('change',()=>sendMixer({loopCaptureTap:inputLoopTap.value}))"),
  'loop capture selector sends loopCaptureTap through the mixer set action');
 (async()=>{
  const sendStart=source.indexOf('        async function sendMixer(');
  const sendEnd=source.indexOf('        inputSource.addEventListener',sendStart);
  assert(sendStart>=0&&sendEnd>sendStart,'locate production sendMixer');
  const sendBody=source.slice(sendStart,sendEnd);
  let snapshot={generation:7},calls=[],errors=[],refreshes=0;
  let rpcHandler=async request=>{calls.push(request);return {ok:true};};
  const sendContext={get snapshot(){return snapshot;},rpc:request=>rpcHandler(request),
   notify:message=>errors.push(message),refresh:()=>{++refreshes;}};
  const sendMixer=vm.runInNewContext(sendBody+'\nsendMixer',sendContext);
  await sendMixer({trim:0.5});
  assert.deepEqual(JSON.parse(JSON.stringify(calls[0])),
   {operation:'mixer',action:'set',inputId:0,generation:7,trim:0.5},
   'trim sends InputId 0 generation-bound mixer set');
  await sendMixer({monitorLevel:0.25},true);
  assert.deepEqual(JSON.parse(JSON.stringify(calls[1])),
   {operation:'mixer',action:'monitor',generation:7,monitorLevel:0.25},
   'monitor level uses the monitor action');
  await sendMixer({loopCaptureTap:'dry'});
  assert.deepEqual(JSON.parse(JSON.stringify(calls[2])),
   {operation:'mixer',action:'set',inputId:0,generation:7,loopCaptureTap:'dry'},
   'dry loop capture tap sends generation-bound mixer set');
  await sendMixer({loopCaptureTap:'wet'});
  assert.deepEqual(JSON.parse(JSON.stringify(calls[3])),
   {operation:'mixer',action:'set',inputId:0,generation:7,loopCaptureTap:'wet'},
   'wet loop capture tap sends generation-bound mixer set');
  rpcHandler=async()=>({ok:false,error:'Input mixer command rejected'});
  await sendMixer({fader:1.5});
  assert.equal(errors.at(-1),'Input mixer command rejected','native mixer rejection surfaces');
  rpcHandler=async()=>{throw Error('transport');};
  await sendMixer({pan:3});
  assert.equal(errors.at(-1),'transport','mixer transport failure surfaces');
  assert.equal(refreshes,6,'every attempted mixer send refreshes telemetry');
  rpcHandler=async request=>{calls.push(request);return {ok:true};};
  snapshot={generation:11};
  await sendMixer({slot:2,backend:'native:eq',enabled:true},false,'fx');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'fx',inputId:0,generation:11,slot:2,backend:'native:eq',enabled:true},
   'selected-slot enable sends the exact generation-bound fx request');
  snapshot={generation:12};
  await sendMixer({slot:1,backend:'native:eq',parameters:{p1Gain:7.5}},false,'fx');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'fx',inputId:0,generation:12,slot:1,backend:'native:eq',parameters:{p1Gain:7.5}},
   'selected-slot parameter edit sends the exact generation-bound fx request');
  snapshot={generation:13};
  await sendMixer({slot:2,backend:'empty'},false,'fx');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'fx',inputId:0,generation:13,slot:2,backend:'empty'},
   'selected-slot clear sends the exact generation-bound empty backend fx request');
  assert.equal(refreshes,9,'every attempted mixer send refreshes telemetry');
  snapshot=null;const beforeNull=calls.length;await sendMixer({mute:true});
  assert.equal(calls.length,beforeNull,'no snapshot sends no mixer request');
  const updateStart=source.indexOf('                const strip=snapshot.mixer?.inputs?.[0];');
  const updateEnd=source.indexOf('            {\n                const state=snapshot.masterRecordState',updateStart);
  assert(updateStart>=0&&updateEnd>updateStart,'locate production mixer UI update');
  const updateBlock=source.slice(updateStart,updateEnd);
  const helperStart=source.indexOf('        const inputEqDefaults=');
  const helperEnd=source.indexOf('        inputFxSlotSelect.addEventListener',helperStart);
  assert(helperStart>=0&&helperEnd>helperStart,'locate production input EQ slot renderer');
  const slotRenderer=source.slice(helperStart,helperEnd);
  const makeEl=()=>({value:'',textContent:'',style:{},attrs:{},disabled:false,setAttribute(name,value){this.attrs[name]=value;}});
  const inputSource=makeEl(),inputLoopTap=makeEl(),inputTrim=makeEl(),inputTrimValue=makeEl(),inputFader=makeEl(),
   inputFaderValue=makeEl(),inputPan=makeEl(),inputPanValue=makeEl(),inputMute=makeEl(),
   inputSolo=makeEl(),monitorLevel=makeEl(),monitorLevelValue=makeEl(),inputMeterLine=makeEl(),
   recordMeterLine=makeEl(),inputCaptureIndicator=makeEl(),inputCaptureWarning=makeEl();
  const inputFxSlotSelect=makeEl(),inputEqEnabled=makeEl(),inputEqReset=makeEl(),inputEqClear=makeEl(),inputEqControls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeEl()]));
  const inputEqOutputs=Object.fromEntries(Object.keys(inputEqControls).map(name=>[name,makeEl()]));
  const inputCompressorEnabled=makeEl(),inputCompressorPreset=makeEl(),inputCompressorControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeEl()]));
  const inputCompressorOutputs=Object.fromEntries(Object.keys(inputCompressorControls).map(name=>[name,makeEl()]));
  const inputDelayEnabled=makeEl(),inputDelayPreset=makeEl(),inputDelaySync=makeEl(),inputDelayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeEl()]));
  const inputDelayOutputs=Object.fromEntries(Object.keys(inputDelayControls).map(name=>[name,makeEl()]));
  const inputDriveEnabled=makeEl(),inputDrivePreset=makeEl(),inputDriveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeEl()]));
  const inputDriveOutputs=Object.fromEntries(Object.keys(inputDriveControls).map(name=>[name,makeEl()]));
  const inputReverbEnabled=makeEl(),inputReverbPreset=makeEl(),inputReverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeEl()]));
  const inputReverbOutputs=Object.fromEntries(Object.keys(inputReverbControls).map(name=>[name,makeEl()]));
  const inputDuskEnabled=makeEl(),inputDuskPreset=makeEl(),inputDuskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeEl()]));
  const inputDuskOutputs=Object.fromEntries(Object.keys(inputDuskControls).map(name=>[name,makeEl()]));
  const updateContext={document:{activeElement:null},snapshot:{},active:true,inputFxSlot:0,inputFxSlotSelect,inputEqEnabled,inputEqReset,inputEqClear,inputEqControls,inputEqOutputs,
   inputCompressorEnabled,inputCompressorPreset,inputCompressorControls,inputCompressorOutputs,
   inputDelayEnabled,inputDelayPreset,inputDelaySync,inputDelayControls,inputDelayOutputs,
   inputDriveEnabled,inputDrivePreset,inputDriveControls,inputDriveOutputs,inputDrivePresetRejected:null,inputDrivePresetGeneration:null,inputFxSlotEpoch:0,
   inputReverbEnabled,inputReverbPreset,inputReverbControls,inputReverbOutputs,
   inputDuskEnabled,inputDuskPreset,inputDuskControls,inputDuskOutputs,inputDuskPresetRejected:null,inputDuskPresetGeneration:null,inputDuskPresetSerial:0,
   inputSource,inputLoopTap,inputTrim,inputTrimValue,inputFader,inputFaderValue,inputPan,inputPanValue,
   inputMute,inputSolo,monitorLevel,monitorLevelValue,inputMeterLine,recordMeterLine,
   inputCaptureIndicator,inputCaptureWarning};
  vm.createContext(updateContext);
  vm.runInContext(slotRenderer,updateContext);
  updateContext.snapshot={mixer:{monitorLevel:0.5,inputs:[
    {sourceMode:'mono-right',trim:0.75,fader:1.25,pan:3.0,mute:true,solo:false,loopCaptureTap:'dry'}]},
   inputMonitor:false,masterRecordState:'idle',
   inputMeter:{peak:0.5,clipped:false},recordMeter:{peak:0,clipped:true}};
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputFxSlotSelect.value,'0','unfocused slot selector displays slot 0');
  assert.equal(inputFxSlotSelect.disabled,false,'slot selector enabled with active audio');
  assert.equal(inputEqEnabled.checked,false,'Missing input FX defaults to bypass');
  assert.equal(inputEqControls.p1Gain.value,0,'Missing EQ snapshot uses the native default');
  assert.equal(inputCompressorEnabled.checked,false,'Missing input Compressor defaults to bypass');
  assert.equal(inputCompressorPreset.value,'','Missing input Compressor defaults to custom preset');
  assert.equal(Number(inputCompressorControls.threshold.value),-16,'Missing input Compressor snapshot uses native threshold default');
  assert.equal(Number(inputCompressorControls.release.value),.15,'Missing input Compressor snapshot uses native release default');
  assert.equal(inputCompressorOutputs.attack.textContent,'0.010','Missing input Compressor attack formats three decimals');
  assert.equal(inputCompressorOutputs.gain.textContent,'2.00','Missing input Compressor gain formats two decimals');
  assert.equal(inputDelayEnabled.checked,false,'Missing input Delay defaults to bypass');
  assert.equal(inputDelayPreset.value,'','Missing input Delay defaults to custom preset');
  assert.equal(inputDelaySync.checked,false,'Missing input Delay sync defaults off');
  assert.equal(Number(inputDelayControls.time.value),.375,'Missing input Delay snapshot uses native time default');
  assert.equal(Number(inputDelayControls.damp.value),3000,'Missing input Delay snapshot uses native damp default');
  assert.equal(Number(inputDelayControls.panDepth.value),.8,'Missing input Delay snapshot uses native pan depth default');
  assert.equal(inputDelayOutputs.time.textContent,'0.38','Missing input Delay time formats two decimals');
  assert.equal(inputDelayOutputs.damp.textContent,'3000.00','Missing input Delay damp formats two decimals');
  assert.equal(inputDriveEnabled.checked,false,'Missing input Drive defaults to bypass');
  assert.equal(inputDrivePreset.value,'','Missing input Drive defaults to custom preset');
  assert.equal(Number(inputDriveControls.amount.value),40,'Missing input Drive snapshot uses native amount default');
  assert.equal(Number(inputDriveControls.shape.value),.5,'Missing input Drive snapshot uses native shape default');
  assert.equal(Number(inputDriveControls.tone.value),4000,'Missing input Drive snapshot uses native tone default');
  assert.equal(Number(inputDriveControls.volume.value),.8,'Missing input Drive snapshot uses native volume default');
  assert.equal(Number(inputDriveControls.mix.value),1,'Missing input Drive snapshot uses native mix default');
  assert.equal(inputDriveOutputs.amount.textContent,'40.00','Missing input Drive amount formats two decimals');
  assert.equal(inputDriveOutputs.shape.textContent,'0.50','Missing input Drive shape formats two decimals');
  assert.equal(inputDriveOutputs.tone.textContent,'4000.00','Missing input Drive tone formats two decimals');
  assert.equal(inputReverbEnabled.checked,false,'Missing input Reverb defaults to bypass');
  assert.equal(inputReverbPreset.value,'','Missing input Reverb defaults to custom preset');
  assert.equal(Number(inputReverbControls.volume.value),1,'Missing input Reverb snapshot uses native volume default');
  assert.equal(Number(inputReverbControls.mix.value),.15,'Missing input Reverb snapshot uses native mix default');
  assert.equal(Number(inputReverbControls.duration.value),1.2,'Missing input Reverb snapshot uses native duration default');
  assert.equal(Number(inputReverbControls.decay.value),1.8,'Missing input Reverb snapshot uses native decay default');
  assert.equal(Number(inputReverbControls.damp.value),20000,'Missing input Reverb snapshot uses native damp default');
  assert.equal(Number(inputReverbControls.predelay.value),0,'Missing input Reverb snapshot uses native predelay default');
  assert.equal(inputReverbOutputs.duration.textContent,'1.20','Missing input Reverb duration formats two decimals');
  assert.equal(inputDuskEnabled.checked,false,'Missing input Dusk defaults to bypass');
  assert.equal(inputDuskPreset.value,'','Missing input Dusk defaults to custom preset');
  assert.equal(Number(inputDuskControls.time.value),1500,'Missing input Dusk snapshot uses native time default');
  assert.equal(Number(inputDuskControls.grainMix.value),.2,'Missing input Dusk snapshot uses native grain mix default');
  assert.equal(Number(inputDuskControls.grainSize.value),.5,'Missing input Dusk snapshot uses native grain size default');
  assert.equal(Number(inputDuskControls.haunt.value),0,'Missing input Dusk snapshot uses native haunt default');
  assert.equal(Number(inputDuskControls.shimmer.value),0,'Missing input Dusk snapshot uses native shimmer default');
  assert.equal(Number(inputDuskControls.verbMix.value),.4,'Missing input Dusk snapshot uses native verb mix default');
  assert.equal(Number(inputDuskControls.panSpeed.value),0,'Missing input Dusk snapshot uses native pan speed default');
  assert.equal(Number(inputDuskControls.panDepth.value),.8,'Missing input Dusk snapshot uses native pan depth default');
  assert.equal(inputDuskOutputs.time.textContent,'1500.00','Missing input Dusk time formats two decimals');
  assert.equal(inputSource.value,'mono-right');
  assert.equal(inputLoopTap.value,'dry','unfocused selector refreshes to native loop capture tap');
  assert.equal(inputTrim.value,0.75);assert.equal(inputTrimValue.textContent,'0.75');
  assert.equal(inputFader.value,1.25);assert.equal(inputFaderValue.textContent,'1.25');
  assert.equal(inputPan.value,3);assert.equal(inputPanValue.textContent,'3.0');
  assert.equal(inputMute.attrs['aria-pressed'],'true');assert.equal(inputMute.style.background,'#f00');
  assert.equal(inputSolo.attrs['aria-pressed'],'false');assert.equal(inputSolo.style.background,'#222');
  assert.equal(monitorLevel.value,0.5);assert.equal(monitorLevelValue.textContent,'0.50');
  assert.equal(inputMeterLine.textContent,'INPUT METER | -6.0 dBFS');
  assert.equal(recordMeterLine.textContent,'REC METER (pre-limiter) | -inf dBFS | CLIP');
  assert.equal(inputCaptureWarning.textContent,'','muted unmonitored input has no warning');
  assert.equal(inputCaptureWarning.hidden,true);
  assert.equal(inputCaptureIndicator.textContent,'','idle master has no capture indicator');
  assert.equal(inputCaptureIndicator.hidden,true);
  updateContext.document.activeElement=inputTrim;
  updateContext.snapshot={mixer:{monitorLevel:0.75,inputs:[
    {sourceMode:'mono-left',trim:0.25,fader:0.5,pan:8.0,mute:false,solo:true,loopCaptureTap:'wet'}]},
   inputMonitor:false,masterRecordState:'recording',
   inputMeter:{peakLeft:0.25,peakRight:0.125},recordMeter:{peak:0.001,clipped:false}};
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputTrim.value,0.75,'focused trim keeps its local slider value');
  assert.equal(inputTrimValue.textContent,'0.75','focused trim keeps its local readout');
  assert.equal(inputSource.value,'mono-left');
  assert.equal(inputLoopTap.value,'wet');
  assert.equal(inputFader.value,0.5);assert.equal(inputPan.value,8);
  assert.equal(inputMute.attrs['aria-pressed'],'false');
  assert.equal(inputSolo.attrs['aria-pressed'],'true');assert.equal(inputSolo.style.background,'#ff0');
  assert.equal(monitorLevelValue.textContent,'0.75');
  assert.equal(inputMeterLine.textContent,'INPUT METER | -12.0 dBFS');
  assert.equal(recordMeterLine.textContent,'REC METER (pre-limiter) | -60.0 dBFS');
  assert(inputCaptureWarning.textContent.includes('INPUT UNMONITORED BUT RECORDED'),'active take warns about unmonitored recorded input');
  assert(inputCaptureWarning.textContent.includes('active master take'),'recording warning identifies the active take');
  assert.equal(inputCaptureWarning.hidden,false);
  assert(inputCaptureIndicator.textContent.includes('CAPTURE')&&inputCaptureIndicator.textContent.includes('unmonitored input'),'recording shows unmonitored capture indicator');
  assert.equal(inputCaptureIndicator.hidden,false);
  updateContext.document.activeElement=inputLoopTap;
  inputLoopTap.value='dry';
  updateContext.snapshot={mixer:{monitorLevel:0.5,inputs:[
    {sourceMode:'stereo',trim:1.0,fader:1.0,pan:5.0,mute:false,solo:false,loopCaptureTap:'wet'}]},
   inputMonitor:false,masterRecordState:'idle',
   inputMeter:{peak:0.5,clipped:false},recordMeter:{peak:0,clipped:false}};
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputLoopTap.value,'dry','focused loop capture selector keeps its local selection');
  assert.equal(inputMeterLine.textContent,'INPUT METER | -6.0 dBFS','tap selection leaves input meter unchanged');
  assert.equal(recordMeterLine.textContent,'REC METER (pre-limiter) | -inf dBFS');
  assert(inputCaptureWarning.textContent.includes('INPUT UNMONITORED BUT RECORDED')&&!inputCaptureWarning.hidden,'tap selection leaves unmonitored warning unchanged');
  updateContext.document.activeElement=inputTrim;
  updateContext.snapshot={mixer:{monitorLevel:0.75,inputs:[
    {sourceMode:'mono-left',trim:0.25,fader:0.5,pan:8.0,mute:false,solo:false,loopCaptureTap:'wet'}]},
   inputMonitor:false,masterRecordState:'idle',
   inputMeter:{peakLeft:0.25,peakRight:0.125},recordMeter:{peak:0.001,clipped:false}};
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputLoopTap.value,'wet','blurred selector refreshes to the native tap');
  assert(inputCaptureWarning.textContent.includes('INPUT UNMONITORED BUT RECORDED')&&inputCaptureWarning.textContent.includes('contributes to M'),'idle unmonitored non-muted input keeps a persistent warning');
  assert.equal(inputCaptureWarning.hidden,false);
  assert.equal(inputCaptureIndicator.textContent,'','idle unmonitored input has no capture indicator');
  assert.equal(inputCaptureIndicator.hidden,true);
  updateContext.snapshot={mixer:{monitorLevel:0.75,inputs:[
    {sourceMode:'mono-left',trim:0.25,fader:0.5,pan:8.0,mute:false,solo:false,loopCaptureTap:'wet'}]},
   inputMonitor:true,masterRecordState:'recording',
   inputMeter:{peakLeft:0.25,peakRight:0.125},recordMeter:{peak:0.001,clipped:false}};
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputCaptureWarning.textContent,'','monitored input has no unmonitored warning');
  assert.equal(inputCaptureWarning.hidden,true);
  assert(inputCaptureIndicator.textContent.includes('CAPTURE')&&inputCaptureIndicator.textContent.includes('performed mix'),'recording still shows capture indicator when monitored');
  assert.equal(inputCaptureIndicator.hidden,false);
  updateContext.snapshot={mixer:{monitorLevel:0.75,inputs:[
    {sourceMode:'mono-left',trim:0.25,fader:0.5,pan:8.0,mute:true,solo:false,loopCaptureTap:'dry'}]},
   inputMonitor:false,masterRecordState:'starting',
   inputMeter:{peakLeft:0.25,peakRight:0.125},recordMeter:{peak:0.001,clipped:false}};
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputCaptureWarning.textContent,'','muted input has no unmonitored warning while recording');
  assert.equal(inputCaptureWarning.hidden,true);
  assert(inputCaptureIndicator.textContent.includes('CAPTURE')&&inputCaptureIndicator.hidden===false,'capture indicator persists during master starting');
  const sixSlot=(slot,enabled,freq,gain)=>({slot,backend:'native:eq',enabled,parameters:{lcFreq:20,p1Freq:freq,p1Gain:gain,hcFreq:20000}});
  const slotSnapshot=(fxSlots,generation=7)=>({generation,mixer:{monitorLevel:0.75,inputs:[
    {sourceMode:'stereo',trim:1,fader:1,pan:5,mute:false,solo:false,loopCaptureTap:'wet',fxSlots}]},
   inputMonitor:true,masterRecordState:'idle',inputMeter:{peak:0,clipped:false},recordMeter:{peak:0,clipped:false}});
  updateContext.inputFxSlot=1;
  updateContext.document.activeElement=null;
  updateContext.snapshot=slotSnapshot([sixSlot(1,false,2000,6),sixSlot(3,true,250,-9)]);
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputFxSlotSelect.value,'1','unfocused slot selector displays the edited slot');
  assert.equal(inputEqEnabled.checked,false,'occupied bypassed slot shows its native bypass state');
  assert.equal(Number(inputEqControls.p1Freq.value),2000,'selected slot displays its own native frequency');
  assert.equal(Number(inputEqControls.p1Gain.value),6,'selected slot displays its own native gain');
  assert.equal(inputEqOutputs.p1Freq.textContent,'2000');assert.equal(inputEqOutputs.p1Gain.textContent,'6.0');
  assert.equal(Number(inputEqControls.hcFreq.value),20000,'selected slot displays its own native high cut');
  assert.equal(Number(inputEqControls.lsFreq.value),100,'missing low shelf uses native default');
  assert.equal(Number(inputEqControls.p2Freq.value),500,'missing second band uses native default');
  assert.equal(Number(inputEqControls.p6Q.value),.707,'missing sixth band Q uses native default');
  assert.equal(Number(inputEqControls.hsFreq.value),5000,'missing high shelf uses native default');
  assert.equal(inputEqOutputs.p2Q.textContent,'0.71','Q displays two decimals');
  assert.equal(inputEqOutputs.hsGain.textContent,'0.0','shelf gain displays one decimal');
  updateContext.document.activeElement=inputEqControls.p1Gain;
  inputEqControls.p1Gain.value='-8';
  updateContext.snapshot=slotSnapshot([sixSlot(1,true,1500,4),sixSlot(3,true,250,-9)],9);
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(Number(inputEqControls.p1Gain.value),-8,'focused selected-slot gain keeps its local edit');
  assert.equal(inputEqOutputs.p1Gain.textContent,'-8.0','focused selected-slot gain keeps its local readout');
  assert.equal(Number(inputEqControls.p1Freq.value),1500,'other selected-slot controls still refresh');
  assert.equal(inputEqEnabled.checked,true,'selected-slot enabled state still refreshes');
  updateContext.document.activeElement=null;
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(Number(inputEqControls.p1Gain.value),4,'blurred selected-slot gain refreshes to native');
  assert.equal(inputEqOutputs.p1Gain.textContent,'4.0');
  updateContext.document.activeElement=inputFxSlotSelect;
  inputFxSlotSelect.value='3';updateContext.inputFxSlot=3;
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputFxSlotSelect.value,'3','focused slot selector keeps its local selection');
  assert.equal(inputEqEnabled.checked,true,'selected enabled slot shows native enabled state');
  assert.equal(Number(inputEqControls.p1Freq.value),250);
  assert.equal(Number(inputEqControls.p1Gain.value),-9);assert.equal(inputEqOutputs.p1Gain.textContent,'-9.0');
  inputFxSlotSelect.value='2';updateContext.inputFxSlot=2;
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(inputFxSlotSelect.value,'2');
  assert.equal(inputEqEnabled.checked,false,'empty selected slot shows bypass');
  assert.equal(Number(inputEqControls.p1Freq.value),1000,'empty selected slot shows native default frequency');
  assert.equal(Number(inputEqControls.p1Gain.value),0,'empty selected slot shows native default gain');
  assert.equal(inputEqOutputs.p1Gain.textContent,'0.0');
  updateContext.active=false;
  vm.runInContext('{'+updateBlock,updateContext);
  assert(inputFxSlotSelect.disabled&&inputEqEnabled.disabled&&inputEqReset.disabled&&inputEqClear.disabled&&Object.values(inputEqControls).every(control=>control.disabled),'slot selector, reset-flat/clear actions and EQ controls disable without active audio');
  assert(inputCompressorEnabled.disabled&&inputCompressorPreset.disabled&&Object.values(inputCompressorControls).every(control=>control.disabled),'input Compressor controls disable without active audio');
  assert(inputDelayEnabled.disabled&&inputDelayPreset.disabled&&inputDelaySync.disabled&&Object.values(inputDelayControls).every(control=>control.disabled),'input Delay controls disable without active audio');
  assert(inputDriveEnabled.disabled&&inputDrivePreset.disabled&&Object.values(inputDriveControls).every(control=>control.disabled),'input Drive controls disable without active audio');
  assert(inputReverbEnabled.disabled&&inputReverbPreset.disabled&&Object.values(inputReverbControls).every(control=>control.disabled),'input Reverb controls disable without active audio');
  assert(inputDuskEnabled.disabled&&inputDuskPreset.disabled&&Object.values(inputDuskControls).every(control=>control.disabled),'input Dusk controls disable without active audio');
  updateContext.active=true;
  const fullEqParams={lcFreq:25,lsFreq:140,lsGain:4.5,p1Freq:1200,p1Gain:-3,p1Q:1.25,p2Freq:350,p2Gain:2.5,p2Q:0.8,p3Freq:900,p3Gain:-1.5,p3Q:2.4,p4Freq:2100,p4Gain:3.5,p4Q:0.6,p5Freq:5100,p5Gain:-4.5,p5Q:1.1,p6Freq:7900,p6Gain:5.5,p6Q:3.2,hsFreq:6200,hsGain:-2.5,hcFreq:18500};
  updateContext.inputFxSlot=3;
  updateContext.snapshot=slotSnapshot([{slot:3,backend:'native:eq',enabled:true,parameters:fullEqParams}],14);
  vm.runInContext('{'+updateBlock,updateContext);
  for(const [name,value] of Object.entries(fullEqParams)){
   assert.equal(Number(inputEqControls[name].value),value,'selected occupied slot displays native '+name);
   const digits=name.endsWith('Gain')?1:name.endsWith('Q')?2:0;
   assert.equal(inputEqOutputs[name].textContent,value.toFixed(digits),'selected occupied slot formats '+name);
  }
  updateContext.document.activeElement=inputEqControls.p4Q;
  inputEqControls.p4Q.value='0.9';
  updateContext.snapshot=slotSnapshot([{slot:3,backend:'native:eq',enabled:true,parameters:{...fullEqParams,p4Q:0.5}}],15);
  vm.runInContext('{'+updateBlock,updateContext);
  assert.equal(Number(inputEqControls.p4Q.value),0.9,'focused remaining EQ control keeps its local edit');
  assert.equal(inputEqOutputs.p4Q.textContent,'0.90');
  assert.equal(Number(inputEqControls.p5Q.value),1.1,'other remaining EQ controls still refresh');
  updateContext.document.activeElement=null;updateContext.inputFxSlot=0;inputFxSlotSelect.value='0';
  {
   const begin=source.indexOf('        // INPUT_FX_SLOT_UI_BEGIN');
   const finish=source.indexOf('        // INPUT_FX_SLOT_UI_END',begin);
   assert(begin>=0&&finish>begin,'locate production input FX slot UI');
   const block=source.slice(source.indexOf('\n',begin)+1,finish);
   const makeControl=()=>({value:'',textContent:'',checked:false,disabled:false,listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const select=makeControl(),enabled=makeControl(),reset=makeControl(),clear=makeControl();
   const controls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeControl()]));
   const outputs=Object.fromEntries(Object.keys(controls).map(name=>[name,makeControl()]));
   const compEnabled=makeControl(),compPreset=makeControl();
   const compControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeControl()]));
   const compOutputs=Object.fromEntries(Object.keys(compControls).map(name=>[name,makeControl()]));
   const delayEnabled=makeControl(),delayPreset=makeControl(),delaySync=makeControl();
   const delayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeControl()]));
   const delayOutputs=Object.fromEntries(Object.keys(delayControls).map(name=>[name,makeControl()]));
   const driveEnabled=makeControl(),drivePreset=makeControl();
   const driveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeControl()]));
   const driveOutputs=Object.fromEntries(Object.keys(driveControls).map(name=>[name,makeControl()]));
   const reverbEnabled=makeControl(),reverbPreset=makeControl();
   const reverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeControl()]));
   const reverbOutputs=Object.fromEntries(Object.keys(reverbControls).map(name=>[name,makeControl()]));
   const duskEnabled=makeControl(),duskPreset=makeControl();
   const duskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeControl()]));
   const duskOutputs=Object.fromEntries(Object.keys(duskControls).map(name=>[name,makeControl()]));
   const eqHeader=fs.readFileSync(path.join(root,'source/core/Equalizer.h'),'utf8');
   const eqBlock=eqHeader.slice(eqHeader.indexOf('eqParameters{{'),eqHeader.indexOf('}};',eqHeader.indexOf('eqParameters{{')));
   const nativeEqDefaults={};
   for(const match of eqBlock.matchAll(/\{"([A-Za-z0-9]+)",([-0-9.]+)f?,/g))nativeEqDefaults[match[1]]=Number(match[2]);
   assert.deepEqual(Object.keys(nativeEqDefaults),inputEqParamIds,'native EQ header defines the 24 parameters in stable order');
   const document={activeElement:null};let presetShows=0;
   const calls=[],errors=[];
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return {ok:true};};
   const context={document,snapshot:slotSnapshot([sixSlot(1,false,2000,6),sixSlot(3,true,250,-9)],7),
    inputFxSlotSelect:select,inputEqEnabled:enabled,inputEqReset:reset,inputEqClear:clear,inputEqControls:controls,inputEqOutputs:outputs,
    inputCompressorEnabled:compEnabled,inputCompressorPreset:compPreset,inputCompressorControls:compControls,inputCompressorOutputs:compOutputs,inputFxPresetSelection:'5',
    inputDelayEnabled:delayEnabled,inputDelayPreset:delayPreset,inputDelaySync:delaySync,inputDelayControls:delayControls,inputDelayOutputs:delayOutputs,
    inputDriveEnabled:driveEnabled,inputDrivePreset:drivePreset,inputDriveControls:driveControls,inputDriveOutputs:driveOutputs,
    inputReverbEnabled:reverbEnabled,inputReverbPreset:reverbPreset,inputReverbControls:reverbControls,inputReverbOutputs:reverbOutputs,
    inputDuskEnabled:duskEnabled,inputDuskPreset:duskPreset,inputDuskControls:duskControls,inputDuskOutputs:duskOutputs,
    showInputFxPresetSelection:()=>{++presetShows;},
    sendMixer,notify:message=>errors.push(message),refresh:()=>{}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.showInputEqSlot=showInputEqSlot;this.readInputFxSlot=()=>inputFxSlot;',context);
   const baseline=JSON.stringify(context.snapshot);
   document.activeElement=select;select.value='1';await select.listeners.change[0]();
   assert.equal(calls.length,0,'slot selection sends no native request');
   assert.equal(errors.length,0,'slot selection has no error');
   assert.equal(context.inputFxPresetSelection,'5','slot selection does not clear the preset selection');
   assert.equal(context.readInputFxSlot(),1,'slot selection changes the edited slot');
   assert(document.activeElement===select,'slot selection keeps selector focus');
   assert.equal(enabled.checked,false,'bypassed slot displays its native bypass');
   assert.equal(Number(controls.p1Freq.value),2000);assert.equal(Number(controls.p1Gain.value),6);
   assert.equal(outputs.p1Freq.textContent,'2000');assert.equal(outputs.p1Gain.textContent,'6.0');
   assert.equal(JSON.stringify(context.snapshot),baseline,'slot selection leaves snapshot state untouched');
   select.value='3';await select.listeners.change[0]();
   assert.equal(enabled.checked,true);assert.equal(Number(controls.p1Freq.value),250);assert.equal(Number(controls.p1Gain.value),-9);
   assert.equal(outputs.p1Gain.textContent,'-9.0');
   assert.equal(calls.length,0,'switching between occupied slots sends no request');
   assert.equal(context.inputFxPresetSelection,'5','switching to enabled slot keeps preset selection');
   select.value='2';await select.listeners.change[0]();
   assert.equal(enabled.checked,false);assert.equal(Number(controls.p1Freq.value),1000);assert.equal(Number(controls.p1Gain.value),0);
   assert.equal(outputs.p1Gain.textContent,'0.0');
   assert.equal(calls.length,0,'switching to an empty slot sends no request');
   assert.equal(JSON.stringify(context.snapshot),baseline,'slot switching never mutates snapshot state');
   select.value='4';await select.listeners.change[0]();
   assert.equal(select.value,'2','invalid slot selection restores the edited slot');
   assert.equal(context.readInputFxSlot(),2);
   assert.equal(calls.length,0,'invalid slot selection sends no request');
   select.value='0';await select.listeners.change[0]();
   assert.equal(context.readInputFxSlot(),0);
   context.snapshot=slotSnapshot([sixSlot(1,false,2000,6),sixSlot(3,true,250,-9)],11);
   controls.p1Freq.value='1500';await controls.p1Freq.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:0,backend:'native:eq',parameters:{p1Freq:1500}},monitorOnly:false,action:'fx'},
    'empty selected slot parameter edit targets that exact slot');
   assert.equal(outputs.p1Freq.textContent,'1500');
   assert.equal(context.inputFxPresetSelection,'','real EQ edit clears the preset selection');
   select.value='1';await select.listeners.change[0]();
   context.inputFxPresetSelection='7';
   enabled.checked=true;await enabled.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:eq',enabled:true},monitorOnly:false,action:'fx'},
    'bypassed selected slot enable toggle targets that exact slot');
   assert.equal(context.inputFxPresetSelection,'');
   select.value='3';await select.listeners.change[0]();
   context.snapshot=slotSnapshot([sixSlot(1,false,2000,6),sixSlot(3,true,250,-9)],12);
   controls.p1Gain.value='-2.5';await controls.p1Gain.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:3,backend:'native:eq',parameters:{p1Gain:-2.5}},monitorOnly:false,action:'fx'},
    'occupied selected slot parameter edit targets that exact slot');
   assert.equal(outputs.p1Gain.textContent,'-2.5');
   document.activeElement=controls.p1Gain;controls.p1Gain.value='-1';
   context.showInputEqSlot(context.snapshot.mixer.inputs[0],3,true);
   assert.equal(Number(controls.p1Gain.value),-1,'focused selected-slot control keeps local value');
   assert.equal(outputs.p1Gain.textContent,'-1.0');
   assert.equal(Number(controls.p1Freq.value),250,'other selected-slot controls still update');
   context.showInputEqSlot(context.snapshot.mixer.inputs[0],3,false);
   assert.equal(Number(controls.p1Gain.value),-9,'slot change refreshes the newly selected control');
   assert.equal(outputs.p1Gain.textContent,'-9.0');
   assert.equal(Number(controls.lsFreq.value),100,'remaining EQ controls show native defaults on slots without stored values');
   assert.equal(outputs.p6Q.textContent,'0.71');
   select.value='1';await select.listeners.change[0]();
   context.snapshot=slotSnapshot([sixSlot(1,false,2000,6),sixSlot(3,true,250,-9)],13);
   context.inputFxPresetSelection='9';
   for(const [name,value,display] of [['p2Freq','350','350'],['p3Q','2.4','2.40'],['lsGain','4.5','4.5'],['hsFreq','6200','6200'],['p6Gain','-4.5','-4.5'],['p6Q','1.2','1.20']]){
    controls[name].value=value;await controls[name].listeners.input[0]();
    assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
     {fields:{slot:1,backend:'native:eq',parameters:{[name]:Number(value)}},monitorOnly:false,action:'fx'},
     'remaining EQ control '+name+' targets only the changed field of the selected slot');
    assert.equal(outputs[name].textContent,display,'remaining EQ control '+name+' formats its readout');
    assert.equal(context.inputFxPresetSelection,'','remaining EQ control '+name+' edit clears preset selection');
    context.inputFxPresetSelection='9';
   }
   context.inputFxPresetSelection='9';document.activeElement=controls.p3Q;controls.p3Q.value='2.2';
   const beforeReset=JSON.stringify(context.snapshot),showsBefore=presetShows;calls.length=0;
   await reset.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:eq',parameters:nativeEqDefaults},monitorOnly:false,action:'fx'},
    'RESET FLAT sends the 24 native EQ defaults to the selected slot with the generation-bound fx request');
   assert.equal(context.inputFxPresetSelection,'','RESET FLAT clears the preset selection');
   assert.equal(presetShows,showsBefore+1,'RESET FLAT immediately refreshes the preset display');
   assert.equal(document.activeElement,controls.p3Q,'RESET FLAT preserves focused EQ control ownership');
   assert.equal(controls.p3Q.value,'2.2','RESET FLAT does not rewrite a focused local edit before native refresh');
   assert.equal(JSON.stringify(context.snapshot),beforeReset,'RESET FLAT leaves snapshot and other slots untouched');
   context.inputFxPresetSelection='9';document.activeElement=reset;calls.length=0;
   await reset.listeners.click[0]();
   assert.equal(document.activeElement,reset,'RESET FLAT keeps its own focused action');
   assert.equal(context.inputFxPresetSelection,'');
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:eq',parameters:nativeEqDefaults},monitorOnly:false,action:'fx'});
   select.value='2';await select.listeners.change[0]();
   context.inputFxPresetSelection='9';calls.length=0;
   await reset.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:2,backend:'native:eq',parameters:nativeEqDefaults},monitorOnly:false,action:'fx'},
    'RESET FLAT targets the selected empty placement as well');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(JSON.stringify(context.snapshot),beforeReset,'RESET FLAT on another slot leaves snapshot slots untouched');
   select.value='1';await select.listeners.change[0]();
   context.inputFxPresetSelection='9';document.activeElement=clear;calls.length=0;
   const beforeClear=JSON.stringify(context.snapshot),clearShows=presetShows;
   await clear.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'empty'},monitorOnly:false,action:'fx'},
    'CLEAR SLOT sends backend empty to the selected placement with the generation-bound fx request');
   assert.equal(context.inputFxPresetSelection,'','CLEAR SLOT clears the preset selection');
   assert.equal(presetShows,clearShows+1,'CLEAR SLOT immediately refreshes the preset display');
   assert.equal(document.activeElement,clear,'CLEAR SLOT keeps its own focused action');
   assert.equal(JSON.stringify(context.snapshot),beforeClear,'CLEAR SLOT leaves snapshot and other slots untouched');
   context.inputFxPresetSelection='9';document.activeElement=controls.p1Freq;calls.length=0;
   await clear.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'empty'},monitorOnly:false,action:'fx'},
    'CLEAR SLOT requests only the selected slot without enable or parameter fields');
   assert.equal(context.inputFxPresetSelection,'','focused-control CLEAR SLOT still clears the preset selection');
   assert.equal(document.activeElement,controls.p1Freq,'CLEAR SLOT preserves focused EQ control ownership');
   select.value='3';await select.listeners.change[0]();
   context.inputFxPresetSelection='9';calls.length=0;
   await clear.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:3,backend:'empty'},monitorOnly:false,action:'fx'},
    'CLEAR SLOT targets the newly selected occupied placement');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(JSON.stringify(context.snapshot),beforeClear,'CLEAR SLOT on another slot leaves snapshot slots untouched');
   console.log('PASS: native INPUT FX slot selector targets all four placements, preserves preset selection/audio state and keeps exact generation-bound request shapes and focus ownership');
   console.log('PASS: native INPUT RESET FLAT sends the 24 source defaults to the selected slot, clears preset selection, preserves focus/other slots and keeps its exact request shape');
   console.log('PASS: native INPUT CLEAR SLOT sends backend empty to the selected slot, clears preset selection, preserves focus/other slots and keeps its exact request shape');
  }
  {
   const compressorHeader=fs.readFileSync(path.join(root,'source/core/Compressor.h'),'utf8');
   const parametersBlock=compressorHeader.slice(compressorHeader.indexOf('compressorParameters{{'),compressorHeader.indexOf('}};',compressorHeader.indexOf('compressorParameters{{')));
   const nativeCompressorDefaults={},nativeCompressorRanges={};
   for(const match of parametersBlock.matchAll(/\{"([A-Za-z0-9]+)",([-0-9.]+)f?,([-0-9.]+)f?,([-0-9.]+)f?\}/g)){
    nativeCompressorDefaults[match[1]]=Number(match[2]);
    nativeCompressorRanges[match[1]]=[Number(match[3]),Number(match[4])];
   }
   assert.deepEqual(Object.keys(nativeCompressorDefaults),inputCompressorParamIds,'native Compressor header defines the 7 parameters in stable order');
   const presetsBlock=compressorHeader.slice(compressorHeader.indexOf('compressorPresetNames{{'),compressorHeader.indexOf('}};',compressorHeader.indexOf('compressorPresetNames{{')));
   const nativeCompressorPresets=[...presetsBlock.matchAll(/"([a-z-]+)"/g)].map(match=>match[1]);
   assert.deepEqual(nativeCompressorPresets,['default','modern','drums','guitar','vocals','soft','hard','sustain','parallel-crush','gentle-glide','snap'],'native Compressor header defines the preset names');
   const compressorSteps={threshold:1,ratio:.1,knee:1,attack:.001,release:.01,gain:.1,mix:.01};
   for(const [name,value] of Object.entries(nativeCompressorDefaults)){
    const [minimum,maximum]=nativeCompressorRanges[name];
    assert(source.includes(`<input id="native-input-compressor-${name}" class="mixer-slider" type="range" min="${minimum}" max="${maximum}" step="${compressorSteps[name]}" value="${value}" aria-label="Input Compressor`),'input Compressor control '+name+' mirrors native descriptor bounds/defaults');
   }
   for(const preset of nativeCompressorPresets)
    assert(source.includes(`<option value="${preset}">${preset}</option>`),'input Compressor preset selector exposes '+preset);
   const begin=source.indexOf('        // INPUT_FX_SLOT_UI_BEGIN');
   const finish=source.indexOf('        // INPUT_FX_SLOT_UI_END',begin);
   assert(begin>=0&&finish>begin,'locate production input FX slot UI for compressor coverage');
   const block=source.slice(source.indexOf('\n',begin)+1,finish);
   const makeControl=()=>({value:'',textContent:'',checked:false,disabled:false,listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const document={activeElement:null};
   const select=makeControl(),enabled=makeControl(),reset=makeControl(),clear=makeControl();
   const controls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeControl()]));
   const outputs=Object.fromEntries(Object.keys(controls).map(name=>[name,makeControl()]));
   const compEnabled=makeControl(),compPreset=makeControl();
   const compControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeControl()]));
   const compOutputs=Object.fromEntries(Object.keys(compControls).map(name=>[name,makeControl()]));
   const delayEnabled=makeControl(),delayPreset=makeControl(),delaySync=makeControl();
   const delayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeControl()]));
   const delayOutputs=Object.fromEntries(Object.keys(delayControls).map(name=>[name,makeControl()]));
   const driveEnabled=makeControl(),drivePreset=makeControl();
   const driveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeControl()]));
   const driveOutputs=Object.fromEntries(Object.keys(driveControls).map(name=>[name,makeControl()]));
   const reverbEnabled=makeControl(),reverbPreset=makeControl();
   const reverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeControl()]));
   const reverbOutputs=Object.fromEntries(Object.keys(reverbControls).map(name=>[name,makeControl()]));
   const duskEnabled=makeControl(),duskPreset=makeControl();
   const duskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeControl()]));
   const duskOutputs=Object.fromEntries(Object.keys(duskControls).map(name=>[name,makeControl()]));
   const compressorSlot={slot:3,backend:'native:compressor',enabled:true,preset:'drums',parameters:{threshold:-20,ratio:6,knee:5,attack:.015,release:.1,gain:4.5,mix:.8}};
   const snapshot=slotSnapshot([sixSlot(1,true,1200,3),compressorSlot],7);
   const calls=[],errors=[];let presetShows=0;
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return {ok:true};};
   const context={document,snapshot,inputFxSlotSelect:select,inputEqEnabled:enabled,inputEqReset:reset,inputEqClear:clear,inputEqControls:controls,inputEqOutputs:outputs,
    inputCompressorEnabled:compEnabled,inputCompressorPreset:compPreset,inputCompressorControls:compControls,inputCompressorOutputs:compOutputs,inputFxPresetSelection:'5',
    inputDelayEnabled:delayEnabled,inputDelayPreset:delayPreset,inputDelaySync:delaySync,inputDelayControls:delayControls,inputDelayOutputs:delayOutputs,
    inputDriveEnabled:driveEnabled,inputDrivePreset:drivePreset,inputDriveControls:driveControls,inputDriveOutputs:driveOutputs,
    inputReverbEnabled:reverbEnabled,inputReverbPreset:reverbPreset,inputReverbControls:reverbControls,inputReverbOutputs:reverbOutputs,
    inputDuskEnabled:duskEnabled,inputDuskPreset:duskPreset,inputDuskControls:duskControls,inputDuskOutputs:duskOutputs,
    showInputFxPresetSelection:()=>{++presetShows;},
    sendMixer,notify:message=>errors.push(message),refresh:()=>{}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.showInputCompressorSlot=showInputCompressorSlot;this.readInputFxSlot=()=>inputFxSlot;',context);
   document.activeElement=null;
   context.showInputCompressorSlot(snapshot.mixer.inputs[0],0,false);
   assert.equal(compEnabled.checked,false,'empty selected slot bypasses input Compressor');
   assert.equal(compPreset.value,'','empty selected slot displays custom Compressor preset');
   for(const name of inputCompressorParamIds)
    assert.equal(Number(compControls[name].value),nativeCompressorDefaults[name],'empty selected slot displays native Compressor default '+name);
   assert.equal(compOutputs.attack.textContent,'0.010');assert.equal(compOutputs.gain.textContent,'2.00');
   select.value='3';await select.listeners.change[0]();
   assert.equal(calls.length,0,'selecting a Compressor slot sends no native request');
   assert.equal(context.inputFxPresetSelection,'5','selecting a Compressor slot keeps the FX library preset selection');
   assert.equal(compEnabled.checked,true,'selected Compressor slot displays native enable');
   assert.equal(compPreset.value,'drums','selected Compressor slot displays its native preset');
   for(const name of inputCompressorParamIds)
    assert.equal(Number(compControls[name].value),compressorSlot.parameters[name],'selected Compressor slot displays native '+name);
   assert.equal(compOutputs.gain.textContent,'4.50');assert.equal(compOutputs.mix.textContent,'0.80');
   assert.equal(Number(controls.p1Gain.value),0,'selected Compressor slot shows EQ defaults without changing snapshot');
   document.activeElement=compControls.release;compControls.release.value='0.3';
   const updatedSnapshot=slotSnapshot([sixSlot(1,true,1200,3),{...compressorSlot,parameters:{...compressorSlot.parameters,release:.2}}],8);
   context.snapshot=updatedSnapshot;
   context.showInputCompressorSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(Number(compControls.release.value),.3,'focused Compressor release keeps local edit');
   assert.equal(compOutputs.release.textContent,'0.30','focused Compressor release keeps local readout');
   assert.equal(Number(compControls.threshold.value),-20,'other Compressor controls still refresh');
   document.activeElement=null;context.showInputCompressorSlot(updatedSnapshot.mixer.inputs[0],3,false);
   assert.equal(Number(compControls.release.value),.2,'blurred Compressor release refreshes to native');
   assert.equal(compOutputs.release.textContent,'0.20');
   document.activeElement=compPreset;compPreset.value='hard';
   context.showInputCompressorSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(compPreset.value,'hard','focused Compressor preset keeps local selection');
   document.activeElement=null;context.showInputCompressorSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(compPreset.value,'drums','blurred Compressor preset refreshes to native');
   select.value='1';await select.listeners.change[0]();
   assert.equal(calls.length,0,'switching to an EQ slot sends no request');
   assert.equal(compEnabled.checked,false,'EQ slot shows Compressor bypass');
   assert.equal(compPreset.value,'','EQ slot shows custom Compressor preset');
   assert.equal(Number(compControls.gain.value),2,'EQ slot shows native Compressor defaults');
   assert.equal(context.inputFxPresetSelection,'5','slot switch keeps FX library preset selection');
   context.inputFxPresetSelection='9';
   compControls.gain.value='3.5';await compControls.gain.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:compressor',parameters:{gain:3.5}},monitorOnly:false,action:'fx'},
    'Compressor parameter edit targets the selected InputId 0 slot with changed field only');
   assert.equal(compOutputs.gain.textContent,'3.50');
   assert.equal(context.inputFxPresetSelection,'','Compressor parameter edit clears FX library preset selection');
   context.inputFxPresetSelection='9';compEnabled.checked=true;await compEnabled.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:compressor',enabled:true},monitorOnly:false,action:'fx'},
    'Compressor enable targets the selected slot');
   assert.equal(context.inputFxPresetSelection,'');
   context.inputFxPresetSelection='9';const showsBeforePreset=presetShows;compPreset.value='drums';await compPreset.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:compressor',preset:'drums'},monitorOnly:false,action:'fx'},
    'Compressor preset targets the selected slot by stable preset name');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(presetShows,showsBeforePreset+1,'Compressor preset edit immediately clears the FX library preset display');
   const beforeCustom=calls.length;compPreset.value='';await compPreset.listeners.change[0]();
   assert.equal(calls.length,beforeCustom,'empty Compressor custom selection sends no request');
   assert.equal(errors.length,0,'Compressor controls have no runtime errors');
   console.log('PASS: native INPUT Compressor controls display per-slot native state/presets/defaults, preserve focus, target the selected slot with exact generation-bound request shapes and clear FX library preset selection');
  }
  {
   const delayHeader=fs.readFileSync(path.join(root,'source/core/DelaySettings.h'),'utf8');
   const controlsBlock=delayHeader.slice(delayHeader.indexOf('delayControls{{'),delayHeader.indexOf('}};',delayHeader.indexOf('delayControls{{')));
   const nativeDelayDefaults={},nativeDelayRanges={},nativeDelaySteps={};
   for(const match of controlsBlock.matchAll(/\{"([A-Za-z0-9]+)",([-0-9.]+),([-0-9.]+),([-0-9.]+),([-0-9.]+)\}/g)){
    nativeDelayDefaults[match[1]]=Number(match[2]);
    nativeDelayRanges[match[1]]=[Number(match[3]),Number(match[4])];
    nativeDelaySteps[match[1]]=Number(match[5]);
   }
   assert.deepEqual(Object.keys(nativeDelayDefaults),['time','repetitions','damp','mix','panSpeed','panDepth','sync'],'native Delay header defines the 7 parameters in stable order');
   const presetsBlock=delayHeader.slice(delayHeader.indexOf('delayPresetNames{'),delayHeader.indexOf('};',delayHeader.indexOf('delayPresetNames{')));
   const nativeDelayPresets=[...presetsBlock.matchAll(/"([a-z0-9-]+)"/g)].map(match=>match[1]);
   assert.deepEqual(nativeDelayPresets,['default','slapback','dotted8th','dub','infinite','ping-pong','short-ambience','tape-echo','rhythmic'],'native Delay header defines the frozen preset names');
   for(const name of inputDelayParamIds){
    const [minimum,maximum]=nativeDelayRanges[name];
    assert(source.includes(`<input id="native-input-delay-${name}" class="mixer-slider" type="range" min="${minimum}" max="${maximum}" step="${nativeDelaySteps[name]}" value="${nativeDelayDefaults[name]}" aria-label="Input Delay`),'input Delay control '+name+' mirrors native descriptor bounds/defaults');
   }
   assert(source.includes(`<input id="native-input-delay-sync" type="checkbox" aria-label="Input Delay sync">`),'input Delay sync checkbox mirrors native 0/1 control');
   for(const preset of nativeDelayPresets)
    assert(source.includes(`<option value="${preset}">${preset}</option>`),'input Delay preset selector exposes '+preset);
   const begin=source.indexOf('        // INPUT_FX_SLOT_UI_BEGIN');
   const finish=source.indexOf('        // INPUT_FX_SLOT_UI_END',begin);
   assert(begin>=0&&finish>begin,'locate production input FX slot UI for Delay coverage');
   const block=source.slice(source.indexOf('\n',begin)+1,finish);
   const makeControl=()=>({value:'',textContent:'',checked:false,disabled:false,listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const document={activeElement:null};
   const select=makeControl(),enabled=makeControl(),reset=makeControl(),clear=makeControl();
   const controls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeControl()]));
   const outputs=Object.fromEntries(Object.keys(controls).map(name=>[name,makeControl()]));
   const compEnabled=makeControl(),compPreset=makeControl();
   const compControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeControl()]));
   const compOutputs=Object.fromEntries(Object.keys(compControls).map(name=>[name,makeControl()]));
   const delayEnabled=makeControl(),delayPreset=makeControl(),delaySync=makeControl();
   const delayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeControl()]));
   const delayOutputs=Object.fromEntries(Object.keys(delayControls).map(name=>[name,makeControl()]));
   const driveEnabled=makeControl(),drivePreset=makeControl();
   const driveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeControl()]));
   const driveOutputs=Object.fromEntries(Object.keys(driveControls).map(name=>[name,makeControl()]));
   const reverbEnabled=makeControl(),reverbPreset=makeControl();
   const reverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeControl()]));
   const reverbOutputs=Object.fromEntries(Object.keys(reverbControls).map(name=>[name,makeControl()]));
   const duskEnabled=makeControl(),duskPreset=makeControl();
   const duskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeControl()]));
   const duskOutputs=Object.fromEntries(Object.keys(duskControls).map(name=>[name,makeControl()]));
   const delaySlot={slot:3,backend:'native:delay',enabled:true,preset:'dub',parameters:{time:.6,repetitions:8,damp:600,mix:.6,panSpeed:.1,panDepth:.8,sync:0}};
   const snapshot=slotSnapshot([sixSlot(1,true,1200,3),delaySlot],7);
   const calls=[],errors=[];let presetShows=0;
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return {ok:true};};
   const context={document,snapshot,inputFxSlotSelect:select,inputEqEnabled:enabled,inputEqReset:reset,inputEqClear:clear,inputEqControls:controls,inputEqOutputs:outputs,
    inputCompressorEnabled:compEnabled,inputCompressorPreset:compPreset,inputCompressorControls:compControls,inputCompressorOutputs:compOutputs,inputFxPresetSelection:'5',
    inputDelayEnabled:delayEnabled,inputDelayPreset:delayPreset,inputDelaySync:delaySync,inputDelayControls:delayControls,inputDelayOutputs:delayOutputs,
    inputDriveEnabled:driveEnabled,inputDrivePreset:drivePreset,inputDriveControls:driveControls,inputDriveOutputs:driveOutputs,
    inputReverbEnabled:reverbEnabled,inputReverbPreset:reverbPreset,inputReverbControls:reverbControls,inputReverbOutputs:reverbOutputs,
    inputDuskEnabled:duskEnabled,inputDuskPreset:duskPreset,inputDuskControls:duskControls,inputDuskOutputs:duskOutputs,
    showInputFxPresetSelection:()=>{++presetShows;},
    sendMixer,notify:message=>errors.push(message),refresh:()=>{}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.showInputDelaySlot=showInputDelaySlot;this.readInputFxSlot=()=>inputFxSlot;',context);
   context.showInputDelaySlot(snapshot.mixer.inputs[0],0,false);
   assert.equal(delayEnabled.checked,false,'empty selected slot bypasses input Delay');
   assert.equal(delayPreset.value,'','empty selected slot displays custom Delay preset');
   assert.equal(delaySync.checked,false,'empty selected slot displays native Delay sync off');
   for(const name of inputDelayParamIds)
    assert.equal(Number(delayControls[name].value),nativeDelayDefaults[name],'empty selected slot displays native Delay default '+name);
   assert.equal(delayOutputs.time.textContent,'0.38');assert.equal(delayOutputs.damp.textContent,'3000.00');
   select.value='3';await select.listeners.change[0]();
   assert.equal(calls.length,0,'selecting a Delay slot sends no native request');
   assert.equal(context.inputFxPresetSelection,'5','selecting a Delay slot keeps the FX library preset selection');
   assert.equal(delayEnabled.checked,true,'selected Delay slot displays native enable');
   assert.equal(delayPreset.value,'dub','selected Delay slot displays its native preset');
   for(const name of inputDelayParamIds)
    assert.equal(Number(delayControls[name].value),delaySlot.parameters[name],'selected Delay slot displays native '+name);
   assert.equal(delayOutputs.time.textContent,'0.60');assert.equal(delayOutputs.mix.textContent,'0.60');
   assert.equal(Number(controls.p1Gain.value),0,'selected Delay slot shows EQ defaults without changing snapshot');
   document.activeElement=delayControls.time;delayControls.time.value='0.25';
   const updatedSnapshot=slotSnapshot([sixSlot(1,true,1200,3),{...delaySlot,parameters:{...delaySlot.parameters,time:.3}}],8);
   context.snapshot=updatedSnapshot;
   context.showInputDelaySlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(Number(delayControls.time.value),.25,'focused Delay time keeps local edit');
   assert.equal(delayOutputs.time.textContent,'0.25','focused Delay time keeps local readout');
   assert.equal(Number(delayControls.mix.value),.6,'other Delay controls still refresh');
   document.activeElement=null;context.showInputDelaySlot(updatedSnapshot.mixer.inputs[0],3,false);
   assert.equal(Number(delayControls.time.value),.3,'blurred Delay time refreshes to native');
   assert.equal(delayOutputs.time.textContent,'0.30');
   document.activeElement=delayPreset;delayPreset.value='slapback';
   context.showInputDelaySlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(delayPreset.value,'slapback','focused Delay preset keeps local selection');
   document.activeElement=null;context.showInputDelaySlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(delayPreset.value,'dub','blurred Delay preset refreshes to native');
   document.activeElement=delaySync;delaySync.checked=true;
   context.showInputDelaySlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(delaySync.checked,true,'focused Delay sync keeps local toggle');
   document.activeElement=null;context.showInputDelaySlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(delaySync.checked,false,'blurred Delay sync refreshes to native');
   select.value='1';await select.listeners.change[0]();
   assert.equal(calls.length,0,'switching to an EQ slot sends no Delay request');
   assert.equal(delayEnabled.checked,false,'EQ slot shows Delay bypass');
   assert.equal(delayPreset.value,'','EQ slot shows custom Delay preset');
   assert.equal(delaySync.checked,false,'EQ slot shows native Delay sync off');
   assert.equal(Number(delayControls.time.value),nativeDelayDefaults.time,'EQ slot shows native Delay time default');
   assert.equal(context.inputFxPresetSelection,'5','slot switch keeps FX library preset selection');
   context.inputFxPresetSelection='9';
   delayControls.mix.value='0.75';await delayControls.mix.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:delay',parameters:{mix:.75}},monitorOnly:false,action:'fx'},
    'Delay parameter edit targets the selected InputId 0 slot with changed field only');
   assert.equal(delayOutputs.mix.textContent,'0.75');
   assert.equal(context.inputFxPresetSelection,'','Delay parameter edit clears FX library preset selection');
   context.inputFxPresetSelection='9';delayEnabled.checked=true;await delayEnabled.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:delay',enabled:true},monitorOnly:false,action:'fx'},
    'Delay enable targets the selected slot');
   assert.equal(context.inputFxPresetSelection,'');
   context.inputFxPresetSelection='9';const showsBeforePreset=presetShows;delayPreset.value='rhythmic';await delayPreset.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:delay',preset:'rhythmic'},monitorOnly:false,action:'fx'},
    'Delay preset targets the selected slot by stable preset name');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(presetShows,showsBeforePreset+1,'Delay preset edit immediately clears the FX library preset display');
   const beforeCustom=calls.length;delayPreset.value='';await delayPreset.listeners.change[0]();
   assert.equal(calls.length,beforeCustom,'empty Delay custom selection sends no request');
   context.inputFxPresetSelection='9';delaySync.checked=true;await delaySync.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:delay',parameters:{sync:1}},monitorOnly:false,action:'fx'},
    'Delay sync sends the changed native 0/1 parameter for the selected slot');
   assert.equal(context.inputFxPresetSelection,'','Delay sync edit clears FX library preset selection');
   delaySync.checked=false;await delaySync.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:delay',parameters:{sync:0}},monitorOnly:false,action:'fx'},
    'Delay sync off sends native zero parameter');
   assert.equal(errors.length,0,'Delay controls have no runtime errors');
   console.log('PASS: native INPUT Delay controls display per-slot native state/presets/defaults, preserve focus, target the selected slot with exact generation-bound request shapes and clear FX library preset selection');
  }
  {
   const distortionHeader=fs.readFileSync(path.join(root,'source/core/DistortionSettings.h'),'utf8');
   const controlsBlock=distortionHeader.slice(distortionHeader.indexOf('distortionControls{{'),distortionHeader.indexOf('}};',distortionHeader.indexOf('distortionControls{{')));
   const nativeDriveDefaults={},nativeDriveRanges={},nativeDriveSteps={};
   for(const match of controlsBlock.matchAll(/\{"([A-Za-z0-9]+)",([-0-9.]+),([-0-9.]+),([-0-9.]+),([-0-9.]+)\}/g)){
    nativeDriveDefaults[match[1]]=Number(match[2]);
    nativeDriveRanges[match[1]]=[Number(match[3]),Number(match[4])];
    nativeDriveSteps[match[1]]=Number(match[5]);
   }
   assert.deepEqual(Object.keys(nativeDriveDefaults),inputDriveParamIds,'native Drive fixed distortion kind defines the 5 parameters in stable order');
   const driveSettingsSource=fs.readFileSync(path.join(root,'source/core/DriveSettings.cpp'),'utf8');
   const presetsBlock=driveSettingsSource.slice(driveSettingsSource.indexOf('distortionPresets[]{'),driveSettingsSource.indexOf('};',driveSettingsSource.indexOf('distortionPresets[]{')));
   const nativeDrivePresets=[...presetsBlock.matchAll(/"([^"]+)"/g)].map(match=>match[1]);
   assert.deepEqual(nativeDrivePresets,['default','tube-warmth','analog-edge','console-slam','bit-crush','tape-saturate'],'native Drive header defines the frozen distortion preset names');
   for(const name of inputDriveParamIds){
    const [minimum,maximum]=nativeDriveRanges[name];
    assert(source.includes(`<input id="native-input-drive-${name}" class="mixer-slider" type="range" min="${minimum}" max="${maximum}" step="${nativeDriveSteps[name]}" value="${nativeDriveDefaults[name]}" aria-label="Input Drive`),'input Drive control '+name+' mirrors native descriptor bounds/defaults');
   }
   assert(source.includes('<input id="native-input-drive-enabled" type="checkbox" aria-label="Input Drive enabled">'),'input Drive enable checkbox mirrors native control');
   for(const preset of nativeDrivePresets)
    assert(source.includes(`<option value="${preset}">${preset}</option>`),'input Drive preset selector exposes '+preset);
   const begin=source.indexOf('        // INPUT_FX_SLOT_UI_BEGIN');
   const finish=source.indexOf('        // INPUT_FX_SLOT_UI_END',begin);
   assert(begin>=0&&finish>begin,'locate production input FX slot UI for Drive coverage');
   const block=source.slice(source.indexOf('\n',begin)+1,finish);
   const makeControl=()=>({value:'',textContent:'',checked:false,disabled:false,listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const document={activeElement:null};
   const select=makeControl(),enabled=makeControl(),reset=makeControl(),clear=makeControl();
   const controls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeControl()]));
   const outputs=Object.fromEntries(Object.keys(controls).map(name=>[name,makeControl()]));
   const compEnabled=makeControl(),compPreset=makeControl();
   const compControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeControl()]));
   const compOutputs=Object.fromEntries(Object.keys(compControls).map(name=>[name,makeControl()]));
   const delayEnabled=makeControl(),delayPreset=makeControl(),delaySync=makeControl();
   const delayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeControl()]));
   const delayOutputs=Object.fromEntries(Object.keys(delayControls).map(name=>[name,makeControl()]));
   const driveEnabled=makeControl(),drivePreset=makeControl();
   const driveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeControl()]));
   const driveOutputs=Object.fromEntries(Object.keys(driveControls).map(name=>[name,makeControl()]));
   const reverbEnabled=makeControl(),reverbPreset=makeControl();
   const reverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeControl()]));
   const reverbOutputs=Object.fromEntries(Object.keys(reverbControls).map(name=>[name,makeControl()]));
   const duskEnabled=makeControl(),duskPreset=makeControl();
   const duskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeControl()]));
   const duskOutputs=Object.fromEntries(Object.keys(duskControls).map(name=>[name,makeControl()]));
   const driveSlot={slot:3,backend:'native:drive',enabled:true,preset:'tube-warmth',parameters:{amount:20,shape:.5,tone:3000,volume:.9,mix:.8}};
   const snapshot=slotSnapshot([sixSlot(1,true,1200,3),driveSlot],7);
   const calls=[],errors=[];let presetShows=0;
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return {ok:true};};
   const context={document,snapshot,inputFxSlotSelect:select,inputEqEnabled:enabled,inputEqReset:reset,inputEqClear:clear,inputEqControls:controls,inputEqOutputs:outputs,
    inputCompressorEnabled:compEnabled,inputCompressorPreset:compPreset,inputCompressorControls:compControls,inputCompressorOutputs:compOutputs,inputFxPresetSelection:'5',
    inputDelayEnabled:delayEnabled,inputDelayPreset:delayPreset,inputDelaySync:delaySync,inputDelayControls:delayControls,inputDelayOutputs:delayOutputs,
    inputDriveEnabled:driveEnabled,inputDrivePreset:drivePreset,inputDriveControls:driveControls,inputDriveOutputs:driveOutputs,
    inputReverbEnabled:reverbEnabled,inputReverbPreset:reverbPreset,inputReverbControls:reverbControls,inputReverbOutputs:reverbOutputs,
    inputDuskEnabled:duskEnabled,inputDuskPreset:duskPreset,inputDuskControls:duskControls,inputDuskOutputs:duskOutputs,
    showInputFxPresetSelection:()=>{++presetShows;},
    sendMixer,notify:message=>errors.push(message),refresh:()=>{}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.showInputDriveSlot=showInputDriveSlot;this.readInputFxSlot=()=>inputFxSlot;',context);
   context.showInputDriveSlot(snapshot.mixer.inputs[0],0,false);
   assert.equal(driveEnabled.checked,false,'empty selected slot bypasses input Drive');
   assert.equal(drivePreset.value,'','empty selected slot displays custom Drive preset');
   for(const name of inputDriveParamIds)
    assert.equal(Number(driveControls[name].value),nativeDriveDefaults[name],'empty selected slot displays native Drive default '+name);
   assert.equal(driveOutputs.amount.textContent,'40.00');assert.equal(driveOutputs.shape.textContent,'0.50');assert.equal(driveOutputs.tone.textContent,'4000.00');
   select.value='3';await select.listeners.change[0]();
   assert.equal(calls.length,0,'selecting a Drive slot sends no native request');
   assert.equal(context.inputFxPresetSelection,'5','selecting a Drive slot keeps the FX library preset selection');
   assert.equal(driveEnabled.checked,true,'selected Drive slot displays native enable');
   assert.equal(drivePreset.value,'tube-warmth','selected Drive slot displays its native preset');
   for(const name of inputDriveParamIds)
    assert.equal(Number(driveControls[name].value),driveSlot.parameters[name],'selected Drive slot displays native '+name);
   assert.equal(driveOutputs.amount.textContent,'20.00');assert.equal(driveOutputs.mix.textContent,'0.80');
   assert.equal(Number(controls.p1Gain.value),0,'selected Drive slot shows EQ defaults without changing snapshot');
   document.activeElement=driveControls.amount;driveControls.amount.value='72';
   const updatedSnapshot=slotSnapshot([sixSlot(1,true,1200,3),{...driveSlot,parameters:{...driveSlot.parameters,amount:60}}],8);
   context.snapshot=updatedSnapshot;
   context.showInputDriveSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(Number(driveControls.amount.value),72,'focused Drive amount keeps local edit');
   assert.equal(driveOutputs.amount.textContent,'72.00','focused Drive amount keeps local readout');
   assert.equal(Number(driveControls.volume.value),.9,'other Drive controls still refresh');
   document.activeElement=null;context.showInputDriveSlot(updatedSnapshot.mixer.inputs[0],3,false);
   assert.equal(Number(driveControls.amount.value),60,'blurred Drive amount refreshes to native');
   assert.equal(driveOutputs.amount.textContent,'60.00');
   document.activeElement=drivePreset;drivePreset.value='tape-saturate';
   context.showInputDriveSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(drivePreset.value,'tape-saturate','focused Drive preset keeps local selection');
   document.activeElement=null;context.showInputDriveSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(drivePreset.value,'tube-warmth','blurred Drive preset refreshes to native');
   select.value='1';await select.listeners.change[0]();
   assert.equal(calls.length,0,'switching to an EQ slot sends no Drive request');
   assert.equal(driveEnabled.checked,false,'EQ slot shows Drive bypass');
   assert.equal(drivePreset.value,'','EQ slot shows custom Drive preset');
   assert.equal(Number(driveControls.amount.value),nativeDriveDefaults.amount,'EQ slot shows native Drive amount default');
   assert.equal(context.inputFxPresetSelection,'5','slot switch keeps FX library preset selection');
   context.inputFxPresetSelection='9';
   driveControls.volume.value='0.55';await driveControls.volume.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:drive',parameters:{volume:.55}},monitorOnly:false,action:'fx'},
    'Drive parameter edit targets the selected InputId 0 slot with changed field only');
   assert.equal(driveOutputs.volume.textContent,'0.55');
   assert.equal(context.inputFxPresetSelection,'','Drive parameter edit clears FX library preset selection');
   context.inputFxPresetSelection='9';driveEnabled.checked=true;await driveEnabled.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:drive',enabled:true},monitorOnly:false,action:'fx'},
    'Drive enable targets the selected slot');
   assert.equal(context.inputFxPresetSelection,'');
   context.inputFxPresetSelection='9';const showsBeforePreset=presetShows;drivePreset.value='analog-edge';await drivePreset.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:drive',preset:'analog-edge'},monitorOnly:false,action:'fx'},
    'Drive preset targets the selected slot by stable preset name');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(presetShows,showsBeforePreset+1,'Drive preset edit immediately clears the FX library preset display');
   const beforeCustom=calls.length;drivePreset.value='';await drivePreset.listeners.change[0]();
   assert.equal(calls.length,beforeCustom,'empty Drive custom selection sends no request');
   assert.equal(errors.length,0,'Drive controls have no runtime errors');
   console.log('PASS: native INPUT Drive controls display per-slot native state/presets/defaults, preserve focus, target the selected slot with exact generation-bound request shapes and clear FX library preset selection');
  }
  {
   const reverbHeader=fs.readFileSync(path.join(root,'source/core/ReverbSettings.h'),'utf8');
   const controlsBlock=reverbHeader.slice(reverbHeader.indexOf('reverbControls{{'),reverbHeader.indexOf('}};',reverbHeader.indexOf('reverbControls{{')));
   const nativeReverbDefaults={},nativeReverbRanges={},nativeReverbSteps={};
   for(const match of controlsBlock.matchAll(/\{"([A-Za-z0-9]+)",([-0-9.]+),([-0-9.]+),([-0-9.]+),([-0-9.]+)\}/g)){
    nativeReverbDefaults[match[1]]=Number(match[2]);
    nativeReverbRanges[match[1]]=[Number(match[3]),Number(match[4])];
    nativeReverbSteps[match[1]]=Number(match[5]);
   }
   assert.deepEqual(Object.keys(nativeReverbDefaults),inputReverbParamIds,'native Reverb header defines the 6 convolution parameters in stable order');
   const presetsBlock=reverbHeader.slice(reverbHeader.indexOf('reverbPresetNames{'),reverbHeader.indexOf('};',reverbHeader.indexOf('reverbPresetNames{')));
   const nativeReverbPresets=[...presetsBlock.matchAll(/"([a-z-]+)"/g)].map(match=>match[1]);
   assert.deepEqual(nativeReverbPresets,['small','studio','medium','large','hall','plate','bright-plate','spring','cathedral','washed-out','tight-drum','ambient-cloud','dark-cave','dub-space','vocal-room','garage','shimmer-hall'],'native Reverb header defines the frozen convolution preset names');
   for(const name of inputReverbParamIds){
    const [minimum,maximum]=nativeReverbRanges[name];
    assert(source.includes(`<input id="native-input-reverb-${name}" class="mixer-slider" type="range" min="${minimum}" max="${maximum}" step="${nativeReverbSteps[name]}" value="${nativeReverbDefaults[name]}" aria-label="Input Reverb`),'input Reverb control '+name+' mirrors native descriptor bounds/defaults');
   }
   assert(source.includes('<input id="native-input-reverb-enabled" type="checkbox" aria-label="Input Reverb enabled">'),'input Reverb enable checkbox mirrors native control');
   for(const preset of nativeReverbPresets)
    assert(source.includes(`<option value="${preset}">${preset}</option>`),'input Reverb preset selector exposes '+preset);
   const begin=source.indexOf('        // INPUT_FX_SLOT_UI_BEGIN');
   const finish=source.indexOf('        // INPUT_FX_SLOT_UI_END',begin);
   assert(begin>=0&&finish>begin,'locate production input FX slot UI for Reverb coverage');
   const block=source.slice(source.indexOf('\n',begin)+1,finish);
   const makeControl=()=>({value:'',textContent:'',checked:false,disabled:false,listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const document={activeElement:null};
   const select=makeControl(),enabled=makeControl(),reset=makeControl(),clear=makeControl();
   const controls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeControl()]));
   const outputs=Object.fromEntries(Object.keys(controls).map(name=>[name,makeControl()]));
   const compEnabled=makeControl(),compPreset=makeControl();
   const compControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeControl()]));
   const compOutputs=Object.fromEntries(Object.keys(compControls).map(name=>[name,makeControl()]));
   const delayEnabled=makeControl(),delayPreset=makeControl(),delaySync=makeControl();
   const delayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeControl()]));
   const delayOutputs=Object.fromEntries(Object.keys(delayControls).map(name=>[name,makeControl()]));
   const driveEnabled=makeControl(),drivePreset=makeControl();
   const driveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeControl()]));
   const driveOutputs=Object.fromEntries(Object.keys(driveControls).map(name=>[name,makeControl()]));
   const reverbEnabled=makeControl(),reverbPreset=makeControl();
   const reverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeControl()]));
   const reverbOutputs=Object.fromEntries(Object.keys(reverbControls).map(name=>[name,makeControl()]));
   const duskEnabled=makeControl(),duskPreset=makeControl();
   const duskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeControl()]));
   const duskOutputs=Object.fromEntries(Object.keys(duskControls).map(name=>[name,makeControl()]));
   const reverbSlot={slot:3,backend:'native:reverb',enabled:true,preset:'hall',parameters:{volume:1,mix:.5,duration:2.5,decay:1.8,damp:5500,predelay:.04}};
   const snapshot=slotSnapshot([sixSlot(1,true,1200,3),reverbSlot],7);
   const calls=[],errors=[];let presetShows=0;
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return {ok:true};};
   const context={document,snapshot,inputFxSlotSelect:select,inputEqEnabled:enabled,inputEqReset:reset,inputEqClear:clear,inputEqControls:controls,inputEqOutputs:outputs,
    inputCompressorEnabled:compEnabled,inputCompressorPreset:compPreset,inputCompressorControls:compControls,inputCompressorOutputs:compOutputs,inputFxPresetSelection:'5',
    inputDelayEnabled:delayEnabled,inputDelayPreset:delayPreset,inputDelaySync:delaySync,inputDelayControls:delayControls,inputDelayOutputs:delayOutputs,
    inputDriveEnabled:driveEnabled,inputDrivePreset:drivePreset,inputDriveControls:driveControls,inputDriveOutputs:driveOutputs,
    inputReverbEnabled:reverbEnabled,inputReverbPreset:reverbPreset,inputReverbControls:reverbControls,inputReverbOutputs:reverbOutputs,
    inputDuskEnabled:duskEnabled,inputDuskPreset:duskPreset,inputDuskControls:duskControls,inputDuskOutputs:duskOutputs,
    showInputFxPresetSelection:()=>{++presetShows;},
    sendMixer,notify:message=>errors.push(message),refresh:()=>{}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.showInputReverbSlot=showInputReverbSlot;this.readInputFxSlot=()=>inputFxSlot;',context);
   context.showInputReverbSlot(snapshot.mixer.inputs[0],0,false);
   assert.equal(reverbEnabled.checked,false,'empty selected slot bypasses input Reverb');
   assert.equal(reverbPreset.value,'','empty selected slot displays custom Reverb preset');
   for(const name of inputReverbParamIds)
    assert.equal(Number(reverbControls[name].value),nativeReverbDefaults[name],'empty selected slot displays native Reverb default '+name);
   assert.equal(reverbOutputs.volume.textContent,'1.00');assert.equal(reverbOutputs.duration.textContent,'1.20');assert.equal(reverbOutputs.damp.textContent,'20000.00');
   select.value='3';await select.listeners.change[0]();
   assert.equal(calls.length,0,'selecting a Reverb slot sends no native request');
   assert.equal(context.inputFxPresetSelection,'5','selecting a Reverb slot keeps the FX library preset selection');
   assert.equal(reverbEnabled.checked,true,'selected Reverb slot displays native enable');
   assert.equal(reverbPreset.value,'hall','selected Reverb slot displays its native preset');
   for(const name of inputReverbParamIds)
    assert.equal(Number(reverbControls[name].value),reverbSlot.parameters[name],'selected Reverb slot displays native '+name);
   assert.equal(reverbOutputs.duration.textContent,'2.50');assert.equal(reverbOutputs.predelay.textContent,'0.04');
   assert.equal(Number(controls.p1Gain.value),0,'selected Reverb slot shows EQ defaults without changing snapshot');
   document.activeElement=reverbControls.damp;reverbControls.damp.value='6200';
   const updatedSnapshot=slotSnapshot([sixSlot(1,true,1200,3),{...reverbSlot,parameters:{...reverbSlot.parameters,damp:8000}}],8);
   context.snapshot=updatedSnapshot;
   context.showInputReverbSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(Number(reverbControls.damp.value),6200,'focused Reverb damp keeps local edit');
   assert.equal(reverbOutputs.damp.textContent,'6200.00','focused Reverb damp keeps local readout');
   assert.equal(Number(reverbControls.mix.value),.5,'other Reverb controls still refresh');
   document.activeElement=null;context.showInputReverbSlot(updatedSnapshot.mixer.inputs[0],3,false);
   assert.equal(Number(reverbControls.damp.value),8000,'blurred Reverb damp refreshes to native');
   assert.equal(reverbOutputs.damp.textContent,'8000.00');
   document.activeElement=reverbPreset;reverbPreset.value='cathedral';
   context.showInputReverbSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(reverbPreset.value,'cathedral','focused Reverb preset keeps local selection');
   document.activeElement=null;context.showInputReverbSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(reverbPreset.value,'hall','blurred Reverb preset refreshes to native');
   select.value='1';await select.listeners.change[0]();
   assert.equal(calls.length,0,'switching to an EQ slot sends no Reverb request');
   assert.equal(reverbEnabled.checked,false,'EQ slot shows Reverb bypass');
   assert.equal(reverbPreset.value,'','EQ slot shows custom Reverb preset');
   assert.equal(Number(reverbControls.duration.value),nativeReverbDefaults.duration,'EQ slot shows native Reverb duration default');
   assert.equal(context.inputFxPresetSelection,'5','slot switch keeps FX library preset selection');
   context.inputFxPresetSelection='9';
   reverbControls.mix.value='0.65';await reverbControls.mix.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:reverb',parameters:{mix:.65}},monitorOnly:false,action:'fx'},
    'Reverb parameter edit targets the selected InputId 0 slot with changed field only');
   assert.equal(reverbOutputs.mix.textContent,'0.65');
   assert.equal(context.inputFxPresetSelection,'','Reverb parameter edit clears FX library preset selection');
   context.inputFxPresetSelection='9';reverbEnabled.checked=true;await reverbEnabled.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:reverb',enabled:true},monitorOnly:false,action:'fx'},
    'Reverb enable targets the selected slot');
   assert.equal(context.inputFxPresetSelection,'');
   context.inputFxPresetSelection='9';const showsBeforePreset=presetShows;reverbPreset.value='shimmer-hall';await reverbPreset.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:reverb',preset:'shimmer-hall'},monitorOnly:false,action:'fx'},
    'Reverb preset targets the selected slot by stable convolution preset name');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(presetShows,showsBeforePreset+1,'Reverb preset edit immediately clears the FX library preset display');
   const beforeCustom=calls.length;reverbPreset.value='';await reverbPreset.listeners.change[0]();
   assert.equal(calls.length,beforeCustom,'empty Reverb custom selection sends no request');
   assert.equal(errors.length,0,'Reverb controls have no runtime errors');
   console.log('PASS: native INPUT Reverb controls display per-slot native state/presets/defaults, preserve focus, target the selected slot with exact generation-bound request shapes and clear FX library preset selection');
  }
  {
   const duskHeader=fs.readFileSync(path.join(root,'source/core/DuskSettings.h'),'utf8');
   const controlsBlock=duskHeader.slice(duskHeader.indexOf('duskControls{{'),duskHeader.indexOf('}};',duskHeader.indexOf('duskControls{{')));
   const nativeDuskDefaults={},nativeDuskRanges={},nativeDuskSteps={};
   for(const match of controlsBlock.matchAll(/\{"([A-Za-z0-9]+)",([-0-9.]+),([-0-9.]+),([-0-9.]+),([-0-9.]+)\}/g)){
    nativeDuskDefaults[match[1]]=Number(match[2]);
    nativeDuskRanges[match[1]]=[Number(match[3]),Number(match[4])];
    nativeDuskSteps[match[1]]=Number(match[5]);
   }
   assert.deepEqual(Object.keys(nativeDuskDefaults),inputDuskParamIds,'native Dusk header defines the 8 controls in stable order');
   const presetsBlock=duskHeader.slice(duskHeader.indexOf('duskPresetNames{'),duskHeader.indexOf('};',duskHeader.indexOf('duskPresetNames{')));
   const nativeDuskPresets=[...presetsBlock.matchAll(/"([a-z-]+)"/g)].map(match=>match[1]);
   assert.deepEqual(nativeDuskPresets,['default','shimmer-pad','ghost-choir','horror-drone','glitch-verb','deep-space','eerie-whisper','frozen-texture'],'native Dusk header defines the frozen preset names');
   for(const name of inputDuskParamIds){
    const [minimum,maximum]=nativeDuskRanges[name];
    assert(source.includes(`<input id="native-input-dusk-${name}" class="mixer-slider" type="range" min="${minimum}" max="${maximum}" step="${nativeDuskSteps[name]}" value="${nativeDuskDefaults[name]}" aria-label="Input Dusk`),'input Dusk control '+name+' mirrors native descriptor bounds/defaults');
   }
   assert(source.includes('<input id="native-input-dusk-enabled" type="checkbox" aria-label="Input Dusk enabled">'),'input Dusk enable checkbox mirrors native control');
   for(const preset of nativeDuskPresets)
    assert(source.includes(`<option value="${preset}">${preset}</option>`),'input Dusk preset selector exposes '+preset);
   const begin=source.indexOf('        // INPUT_FX_SLOT_UI_BEGIN');
   const finish=source.indexOf('        // INPUT_FX_SLOT_UI_END',begin);
   assert(begin>=0&&finish>begin,'locate production input FX slot UI for Dusk coverage');
   const block=source.slice(source.indexOf('\n',begin)+1,finish);
   const makeControl=()=>({value:'',textContent:'',checked:false,disabled:false,listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const document={activeElement:null};
   const select=makeControl(),enabled=makeControl(),reset=makeControl(),clear=makeControl();
   const controls=Object.fromEntries(inputEqParamIds.map(name=>[name,makeControl()]));
   const outputs=Object.fromEntries(Object.keys(controls).map(name=>[name,makeControl()]));
   const compEnabled=makeControl(),compPreset=makeControl();
   const compControls=Object.fromEntries(inputCompressorParamIds.map(name=>[name,makeControl()]));
   const compOutputs=Object.fromEntries(Object.keys(compControls).map(name=>[name,makeControl()]));
   const delayEnabled=makeControl(),delayPreset=makeControl(),delaySync=makeControl();
   const delayControls=Object.fromEntries(inputDelayParamIds.map(name=>[name,makeControl()]));
   const delayOutputs=Object.fromEntries(Object.keys(delayControls).map(name=>[name,makeControl()]));
   const driveEnabled=makeControl(),drivePreset=makeControl();
   const driveControls=Object.fromEntries(inputDriveParamIds.map(name=>[name,makeControl()]));
   const driveOutputs=Object.fromEntries(Object.keys(driveControls).map(name=>[name,makeControl()]));
   const reverbEnabled=makeControl(),reverbPreset=makeControl();
   const reverbControls=Object.fromEntries(inputReverbParamIds.map(name=>[name,makeControl()]));
   const reverbOutputs=Object.fromEntries(Object.keys(reverbControls).map(name=>[name,makeControl()]));
   const duskEnabled=makeControl(),duskPreset=makeControl();
   const duskControls=Object.fromEntries(inputDuskParamIds.map(name=>[name,makeControl()]));
   const duskOutputs=Object.fromEntries(Object.keys(duskControls).map(name=>[name,makeControl()]));
   const duskSlot={slot:3,backend:'native:dusk',enabled:true,preset:'ghost-choir',parameters:{time:980,grainMix:.3,grainSize:.8,haunt:413,shimmer:0,verbMix:.5,panSpeed:0,panDepth:.8}};
   const snapshot=slotSnapshot([sixSlot(1,true,1200,3),duskSlot],7);
   const calls=[],errors=[];let presetShows=0,reply={ok:true};
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return reply;};
   const context={document,snapshot,inputFxSlotSelect:select,inputEqEnabled:enabled,inputEqReset:reset,inputEqClear:clear,inputEqControls:controls,inputEqOutputs:outputs,
    inputCompressorEnabled:compEnabled,inputCompressorPreset:compPreset,inputCompressorControls:compControls,inputCompressorOutputs:compOutputs,inputFxPresetSelection:'5',
    inputDelayEnabled:delayEnabled,inputDelayPreset:delayPreset,inputDelaySync:delaySync,inputDelayControls:delayControls,inputDelayOutputs:delayOutputs,
    inputDriveEnabled:driveEnabled,inputDrivePreset:drivePreset,inputDriveControls:driveControls,inputDriveOutputs:driveOutputs,
    inputReverbEnabled:reverbEnabled,inputReverbPreset:reverbPreset,inputReverbControls:reverbControls,inputReverbOutputs:reverbOutputs,
    inputDuskEnabled:duskEnabled,inputDuskPreset:duskPreset,inputDuskControls:duskControls,inputDuskOutputs:duskOutputs,
    showInputFxPresetSelection:()=>{++presetShows;},
    sendMixer,notify:message=>errors.push(message),refresh:()=>{}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.showInputDuskSlot=showInputDuskSlot;this.readInputFxSlot=()=>inputFxSlot;',context);
   context.showInputDuskSlot(snapshot.mixer.inputs[0],0,false);
   assert.equal(duskEnabled.checked,false,'empty selected slot bypasses input Dusk');
   assert.equal(duskPreset.value,'','empty selected slot displays custom Dusk preset');
   for(const name of inputDuskParamIds)
    assert.equal(Number(duskControls[name].value),nativeDuskDefaults[name],'empty selected slot displays native Dusk default '+name);
   assert.equal(duskOutputs.time.textContent,'1500.00');assert.equal(duskOutputs.grainMix.textContent,'0.20');assert.equal(duskOutputs.haunt.textContent,'0.00');
   select.value='3';await select.listeners.change[0]();
   assert.equal(calls.length,0,'selecting a Dusk slot sends no native request');
   assert.equal(context.inputFxPresetSelection,'5','selecting a Dusk slot keeps the FX library preset selection');
   assert.equal(duskEnabled.checked,true,'selected Dusk slot displays native enable');
   assert.equal(duskPreset.value,'ghost-choir','selected Dusk slot displays its native preset');
   for(const name of inputDuskParamIds)
    assert.equal(Number(duskControls[name].value),duskSlot.parameters[name],'selected Dusk slot displays native '+name);
   assert.equal(duskOutputs.time.textContent,'980.00');assert.equal(duskOutputs.haunt.textContent,'413.00');
   assert.equal(Number(controls.p1Gain.value),0,'selected Dusk slot shows EQ defaults without changing snapshot');
   document.activeElement=duskControls.grainMix;duskControls.grainMix.value='0.65';
   const updatedSnapshot=slotSnapshot([sixSlot(1,true,1200,3),{...duskSlot,parameters:{...duskSlot.parameters,grainMix:.66}}],8);
   context.snapshot=updatedSnapshot;
   context.showInputDuskSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(Number(duskControls.grainMix.value),.65,'focused Dusk grain mix keeps local edit');
   assert.equal(duskOutputs.grainMix.textContent,'0.65','focused Dusk grain mix keeps local readout');
   assert.equal(Number(duskControls.time.value),980,'other Dusk controls still refresh');
   document.activeElement=null;context.showInputDuskSlot(updatedSnapshot.mixer.inputs[0],3,false);
   assert.equal(Number(duskControls.grainMix.value),.66,'blurred Dusk grain mix refreshes to native');
   assert.equal(duskOutputs.grainMix.textContent,'0.66');
   document.activeElement=duskPreset;duskPreset.value='frozen-texture';
   context.showInputDuskSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(duskPreset.value,'frozen-texture','focused Dusk preset keeps local selection');
   document.activeElement=null;context.showInputDuskSlot(updatedSnapshot.mixer.inputs[0],3,true);
   assert.equal(duskPreset.value,'ghost-choir','blurred Dusk preset refreshes to native');
   document.activeElement=duskPreset;duskPreset.value='deep-space';reply={ok:false,error:'rejected'};
   await duskPreset.listeners.change[0]();
   assert.equal(duskPreset.value,'ghost-choir','rejected Dusk preset restores focused native selection');
   assert.equal(document.activeElement,duskPreset,'rejected Dusk preset preserves focus');
   assert.equal(context.inputFxPresetSelection,'','rejected Dusk preset clears provisional library selection');
   reply={ok:true};document.activeElement=null;context.inputFxPresetSelection='5';
   select.value='1';await select.listeners.change[0]();
   assert.equal(calls.length,1,'rejected Dusk preset sent one request total');
   assert.equal(duskEnabled.checked,false,'EQ slot shows Dusk bypass');
   assert.equal(duskPreset.value,'','EQ slot shows custom Dusk preset');
   assert.equal(Number(duskControls.time.value),nativeDuskDefaults.time,'EQ slot shows native Dusk time default');
   assert.equal(context.inputFxPresetSelection,'5','slot switch keeps FX library preset selection');
   context.inputFxPresetSelection='9';
   duskControls.grainMix.value='0.65';await duskControls.grainMix.listeners.input[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:dusk',parameters:{grainMix:.65}},monitorOnly:false,action:'fx'},
    'Dusk parameter edit targets the selected InputId 0 slot with changed field only');
   assert.equal(duskOutputs.grainMix.textContent,'0.65');
   assert.equal(context.inputFxPresetSelection,'','Dusk parameter edit clears FX library preset selection');
   context.inputFxPresetSelection='9';duskEnabled.checked=true;await duskEnabled.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:dusk',enabled:true},monitorOnly:false,action:'fx'},
    'Dusk enable targets the selected slot');
   assert.equal(context.inputFxPresetSelection,'');
   context.inputFxPresetSelection='9';const showsBeforePreset=presetShows;duskPreset.value='frozen-texture';await duskPreset.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
    {fields:{slot:1,backend:'native:dusk',preset:'frozen-texture'},monitorOnly:false,action:'fx'},
    'Dusk preset targets the selected slot by stable preset name');
   assert.equal(context.inputFxPresetSelection,'');
   assert.equal(presetShows,showsBeforePreset+1,'Dusk preset edit immediately clears the FX library preset display');
   const beforeCustom=calls.length;duskPreset.value='';await duskPreset.listeners.change[0]();
   assert.equal(calls.length,beforeCustom,'empty Dusk custom selection sends no request');
   assert.equal(errors.length,0,'Dusk controls have no runtime errors');
   console.log('PASS: native INPUT Dusk controls display per-slot native state/presets/defaults, preserve focus, target the selected slot with exact generation-bound request shapes, fence rejected presets and clear FX library preset selection');
  }
  {
   const begin=source.indexOf('        // INPUT_FX_PRESET_UI_BEGIN');
   const end=source.indexOf('        // INPUT_FX_PRESET_UI_END',begin);
   assert(begin>=0&&end>begin,'locate production input FX preset UI');
   const block=source.slice(source.indexOf('\n',begin)+1,end);
   const makeNode=()=>({value:'',textContent:'',disabled:false,children:[],appendChild(child){this.children.push(child);},replaceChildren(){this.children=[];}});
   const makeControl=()=>({...makeNode(),listeners:{},addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);}});
   const select=makeControl(),name=makeControl(),save=makeControl(),renameControl=makeControl(),duplicateControl=makeControl(),moveUpControl=makeControl(),moveDownControl=makeControl(),del=makeControl();
   const document={activeElement:null,createElement(tag){const node=makeNode();node.tag=tag;return node;}};
   duplicateControl.focus=()=>{document.activeElement=duplicateControl;};
   moveUpControl.focus=()=>{document.activeElement=moveUpControl;};
   moveDownControl.focus=()=>{document.activeElement=moveDownControl;};
   const calls=[],errors=[];let refreshes=0,reply={ok:true};
   const sendMixer=async(fields,monitorOnly,action)=>{calls.push({fields,monitorOnly,action});return reply;};
   const context={document,inputFxPresetSelect:select,inputFxPresetName:name,inputFxPresetSave:save,inputFxPresetRename:renameControl,inputFxPresetDuplicate:duplicateControl,inputFxPresetMoveUp:moveUpControl,inputFxPresetMoveDown:moveDownControl,inputFxPresetDelete:del,
    sendMixer,notify:message=>errors.push(message),refresh:()=>{++refreshes;}};
   vm.createContext(context);
   vm.runInContext(block+'\nthis.syncInputFxPresetOptions=syncInputFxPresetOptions;',context);
   assert(source.includes('id="native-input-fx-preset"')&&source.includes('aria-label="Input FX preset"'),'preset selector markup');
   assert(source.includes('id="native-input-fx-preset-rename"')&&source.includes('>RENAME PRESET</button>'),'preset rename control markup');
   assert(source.includes('id="native-input-fx-preset-duplicate"')&&source.includes('>DUPLICATE PRESET</button>'),'preset duplicate control markup');
   assert(source.includes('id="native-input-fx-preset-move-up"')&&source.includes('>MOVE UP</button>'),'preset move up control markup');
   assert(source.includes('id="native-input-fx-preset-move-down"')&&source.includes('>MOVE DOWN</button>'),'preset move down control markup');
   assert(source.includes("syncInputFxPresetOptions(snapshot.mixer?.presets,active)"),'refresh synchronizes the input FX preset library');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'}],true);
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','-- CUSTOM --'],['2','<b>Lead</b>'],['5','Bass']],
    'preset options use stable IDs and plain-text names');
   assert.equal(select.disabled,false);assert.equal(name.disabled,false);assert.equal(save.disabled,false);
   assert.equal(del.disabled,true,'delete disabled without selection');
   assert.equal(renameControl.disabled,true,'rename disabled without selection');
   assert.equal(duplicateControl.disabled,true,'duplicate disabled without selection');
   assert.equal(moveUpControl.disabled,true,'move up disabled without selection');
   assert.equal(moveDownControl.disabled,true,'move down disabled without selection');
   document.activeElement=select;
   select.value='2';await select.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:2},monitorOnly:false,action:'applyPreset'},
    'preset selection applies by stable numeric ID');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'}],true);
   assert.equal(select.value,'2');assert.equal(del.disabled,false,'successful selection enables delete');
   assert.equal(renameControl.disabled,false,'successful selection enables rename');
   assert.equal(duplicateControl.disabled,false,'successful selection enables duplicate');
   assert.equal(moveUpControl.disabled,true,'successful first selection disables move up');
   assert.equal(moveDownControl.disabled,false,'successful first selection enables move down');
   reply={ok:false,error:'rejected'};select.value='5';await select.listeners.change[0]();
   assert.equal(calls.at(-1).fields.presetId,5);
   assert.equal(select.value,'2','focused rejected apply restores the previous displayed option immediately');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'}],true);
   assert.equal(select.value,'2','rejected apply restores the previous selection');
   assert.equal(del.disabled,false,'rejected apply keeps delete state for previous selection');
   reply={ok:false,error:'rejected'};select.value='5';await select.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:5},monitorOnly:false,action:'applyPreset'},
    'rejected option can be selected again');
   assert.equal(select.value,'2','repeated rejected apply restores previous displayed option');
   select.value='';await select.listeners.change[0]();
   assert.equal(select.value,'');assert.equal(del.disabled,true,'focused custom selection disables delete');
   assert.equal(renameControl.disabled,true,'focused custom selection disables rename');
   assert.equal(duplicateControl.disabled,true,'focused custom selection disables duplicate');
   assert.equal(moveUpControl.disabled,true,'focused custom selection disables move up');
   assert.equal(moveDownControl.disabled,true,'focused custom selection disables move down');
   select.value='5';await select.listeners.change[0]();
   assert.equal(select.value,'','focused rejected apply from custom restores custom display');
   assert.equal(del.disabled,true,'rejected apply from custom leaves delete disabled');
   reply={ok:true};select.value='2';await select.listeners.change[0]();
   assert.equal(select.value,'2');assert.equal(del.disabled,false,'focused accepted apply keeps DOM and delete state consistent');
   select.value='2';name.value='   ';await save.listeners.click[0]();
   assert.equal(calls.at(-1).action,'applyPreset','whitespace-only name sends no save');
   assert.equal(errors.at(-1),'Enter an input FX preset name');
   name.value='Guitar DI';reply={ok:true,preset:{id:9,name:'Guitar DI'}};await save.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{name:'Guitar DI'},monitorOnly:false,action:'savePreset'},
    'save captures the FX-only preset by name');
   assert.equal(name.value,'','successful save clears the name field');
   assert.equal(del.disabled,true,'focused save keeps delete disabled until the saved option is displayed');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'}],true);
   assert.equal(select.value,'','a stale snapshot before the saved option appears displays custom');
   assert.equal(del.disabled,true,'stale refresh preserves the pending saved selection without enabling delete');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'},{id:9,name:'Guitar DI'}],true);
   assert.equal(select.value,'9','saved preset is selected after the library updates');
   assert.equal(del.disabled,false,'focused library refresh enables delete for the saved selection');
   select.value='9';reply={ok:true};await del.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:9},monitorOnly:false,action:'deletePreset'},
    'delete targets the selected stable ID');
   assert.equal(select.value,'','focused delete clears the displayed selection immediately');
   assert.equal(del.disabled,true,'focused delete disables delete immediately');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'}],true);
   assert.deepEqual(select.children.map(o=>o.value),['','2','5'],'deleted preset is removed');
   assert.equal(select.value,'');assert.equal(del.disabled,true,'deleted selection returns to custom');
   reply={ok:true};select.value='5';await select.listeners.change[0]();
   assert.equal(select.value,'5');assert.equal(del.disabled,false);
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass 2'}],true);
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','-- CUSTOM --'],['2','<b>Lead</b>'],['5','Bass 2']],
    'focused library rebuild refreshes options');
   assert.equal(select.value,'5','focused library rename rebuild preserves the selected display');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'}],true);
   assert.deepEqual(select.children.map(o=>o.value),['','2'],'focused library rebuild removes deleted preset option');
   assert.equal(select.value,'','focused library rebuild clears removed selection display');
   assert.equal(del.disabled,true,'focused library rebuild disables delete for removed selection');
   assert.equal(renameControl.disabled,true,'focused library rebuild disables rename for removed selection');
   assert.equal(duplicateControl.disabled,true,'focused library rebuild disables duplicate for removed selection');
   assert.equal(moveUpControl.disabled,true,'focused library rebuild disables removed move up');
   assert.equal(moveDownControl.disabled,true,'focused library rebuild disables removed move down');
   const beforeRenameCalls=calls.length;
   select.value='';await renameControl.listeners.click[0]();
   assert.equal(calls.length,beforeRenameCalls,'rename without selection sends no request');
   assert.equal(errors.at(-1),'Select an input FX preset to rename');
   reply={ok:true};select.value='2';await select.listeners.change[0]();
   assert.equal(renameControl.disabled,false,'successful selection enables rename');
   name.value='   ';await renameControl.listeners.click[0]();
   assert.equal(calls.at(-1).action,'applyPreset','whitespace-only name sends no rename');
   assert.equal(errors.at(-1),'Enter an input FX preset name');
   name.value='Lead Renamed Ñ';reply={ok:false,error:'Input FX preset name already exists'};await renameControl.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:2,name:'Lead Renamed Ñ'},monitorOnly:false,action:'renamePreset'},
    'rename targets the selected stable ID with the typed UTF-8 name');
   assert.equal(select.value,'2','rejected rename preserves active selection');
   assert.equal(name.value,'Lead Renamed Ñ','rejected rename preserves typed name for correction');
   assert.equal(renameControl.disabled,false);assert.equal(del.disabled,false,'rejected rename preserves rename/delete state');
   document.activeElement=renameControl;
   reply={ok:true,preset:{id:2,name:'Lead Renamed Ñ'}};await renameControl.listeners.click[0]();
   assert.equal(select.value,'2','accepted rename preserves stable selected option');
   assert.equal(name.value,'','successful rename clears the name field');
   assert.equal(document.activeElement,renameControl,'rename keeps control focus');
   assert.equal(del.disabled,false);assert.equal(renameControl.disabled,false,'successful rename keeps rename/delete state coherent');
   context.syncInputFxPresetOptions([{id:2,name:'Lead Renamed Ñ'},{id:5,name:'Bass'}],true);
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','-- CUSTOM --'],['2','Lead Renamed Ñ'],['5','Bass']],
    'library refresh displays renamed UTF-8 preset under the same stable ID');
   assert.equal(select.value,'2');assert.equal(del.disabled,false);assert.equal(renameControl.disabled,false);
   assert.equal(document.activeElement,renameControl,'focused library rebuild preserves rename control focus');
   // Duplicate uses the NAME field, validates locally before sending, keeps the
   // selected source on rejection and selects the new stable ID on success.
   const beforeDuplicateCalls=calls.length;
   select.value='';await duplicateControl.listeners.click[0]();
   assert.equal(calls.length,beforeDuplicateCalls,'duplicate without selection sends no request');
   assert.equal(errors.at(-1),'Select an input FX preset to duplicate');
   select.value='2';name.value='   ';await duplicateControl.listeners.click[0]();
   assert.equal(calls.length,beforeDuplicateCalls,'whitespace-only name sends no duplicate');
   assert.equal(errors.at(-1),'Enter an input FX preset name');
   document.activeElement=duplicateControl;
   name.value='Lead Copy';reply={ok:false,error:'Input FX preset name already exists'};await duplicateControl.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:2,name:'Lead Copy'},monitorOnly:false,action:'duplicatePreset'},
    'duplicate targets the selected stable ID with the typed UTF-8 name');
   assert.equal(select.value,'2','rejected duplicate preserves active selection');
   assert.equal(name.value,'Lead Copy','rejected duplicate preserves typed name for correction');
   assert.equal(duplicateControl.disabled,false);assert.equal(renameControl.disabled,false);assert.equal(del.disabled,false,'rejected duplicate preserves preset control state');
   assert.equal(document.activeElement,duplicateControl,'rejected duplicate preserves duplicate focus');
   name.value='Lead Copy Ñ';reply={ok:true,preset:{id:6,name:'Lead Copy Ñ'}};await duplicateControl.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:2,name:'Lead Copy Ñ'},monitorOnly:false,action:'duplicatePreset'},
    'duplicate retry sends the corrected UTF-8 name');
   assert.equal(name.value,'','successful duplicate clears the name field');
   assert.equal(select.value,'','focused duplicate keeps display coherent until the new option appears');
   assert.equal(duplicateControl.disabled,true,'focused duplicate disables duplicate until the new option appears');
   document.activeElement=null; // A real browser blurs a control when it is disabled.
   context.syncInputFxPresetOptions([{id:2,name:'Lead Renamed Ñ'},{id:5,name:'Bass'}],true);
   assert.equal(select.value,'','stale refresh preserves the pending duplicate selection');
   assert.equal(duplicateControl.disabled,true,'stale refresh keeps duplicate disabled for the pending selection');
   assert.equal(document.activeElement,null,'stale refresh does not restore focus before the option exists');
   context.syncInputFxPresetOptions([{id:2,name:'Lead Renamed Ñ'},{id:5,name:'Bass'},{id:6,name:'Lead Copy Ñ'}],true);
   assert.equal(select.value,'6','duplicated preset is selected after the library updates');
   assert.equal(duplicateControl.disabled,false);assert.equal(renameControl.disabled,false);assert.equal(del.disabled,false,'library refresh enables state for the duplicated selection');
   assert.equal(document.activeElement,duplicateControl,'focused library rebuild restores duplicate control focus after browser blur');
   // Move up/down uses the selected visible preset, local bounds guards, exact
   // direction request shape and keeps selection/focus across reorder refreshes.
   assert.equal(moveUpControl.disabled,false,'move up enabled for non-first selection');
   assert.equal(moveDownControl.disabled,true,'move down disabled for last selection');
   const beforeMoveCalls=calls.length;
   select.value='';await moveUpControl.listeners.click[0]();
   assert.equal(calls.length,beforeMoveCalls,'move without selection sends no request');
   assert.equal(errors.at(-1),'Select an input FX preset to move');
   select.value='6';await moveDownControl.listeners.click[0]();
   assert.equal(calls.length,beforeMoveCalls,'move down at last position sends no request');
   assert.equal(errors.at(-1),'Input FX preset is already last');
   document.activeElement=moveUpControl;
   select.value='5';reply={ok:true,preset:{id:5,name:'Bass'}};await moveUpControl.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:5,direction:'up'},monitorOnly:false,action:'movePreset'},
    'move up targets the selected stable ID with exact direction');
   assert.equal(select.value,'5','accepted move preserves the selected stable ID');
   assert.equal(document.activeElement,moveUpControl,'accepted move keeps move focus');
   reply={ok:false,error:'Input FX preset is already first'};await moveUpControl.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:5,direction:'up'},monitorOnly:false,action:'movePreset'},
    'rejected move retry sends the exact request');
   assert.equal(select.value,'5','rejected move preserves active selection');
   document.activeElement=moveDownControl;
   reply={ok:true,preset:{id:5,name:'Bass'}};await moveDownControl.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{fields:{presetId:5,direction:'down'},monitorOnly:false,action:'movePreset'},
    'move down targets the selected stable ID with exact direction');
   assert.equal(select.value,'5');assert.equal(document.activeElement,moveDownControl,'accepted move down keeps focus');
   context.syncInputFxPresetOptions([{id:2,name:'Lead Renamed Ñ'},{id:6,name:'Lead Copy Ñ'},{id:5,name:'Bass'}],true);
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','-- CUSTOM --'],['2','Lead Renamed Ñ'],['6','Lead Copy Ñ'],['5','Bass']],
    'library reorder refresh displays native preset order');
   assert.equal(select.value,'5','library reorder refresh keeps selected stable ID');
   assert.equal(moveUpControl.disabled,false,'moved-down selection enables move up');
   assert.equal(moveDownControl.disabled,true,'last selection disables move down');
   assert.equal(document.activeElement,moveDownControl,'focused disabled move control retains recovery ownership');
   document.activeElement=null; // A real browser blurs a control when it is disabled.
   context.syncInputFxPresetOptions([{id:5,name:'Bass'},{id:2,name:'Lead Renamed Ñ'},{id:6,name:'Lead Copy Ñ'}],true);
   assert.equal(moveDownControl.disabled,false,'library reorder enables move down for selected preset');
   assert.equal(moveUpControl.disabled,true,'first selection disables move up');
   assert.equal(document.activeElement,moveDownControl,'library refresh restores focus to enabled move control after browser blur');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'}],false);
   assert(select.disabled&&name.disabled&&save.disabled&&renameControl.disabled&&duplicateControl.disabled&&moveUpControl.disabled&&moveDownControl.disabled&&del.disabled,'preset controls disable without active audio');
   console.log('PASS: native INPUT FX preset library selector/save/rename/duplicate/move/delete controls share exact request shapes, stable IDs and focused ownership');
  }
  // Input FX editing belongs to the Effects Controls input tab, never to the
  // INPUT mixer/router strip. Check the production markup/placement and the
  // production tab/scope controller against actual input IDs.
  {
   const inputMarkupStart=source.indexOf('input.innerHTML = `');
   const inputMarkupEnd=source.indexOf('`;',inputMarkupStart);
   assert(inputMarkupStart>=0&&inputMarkupEnd>inputMarkupStart,'locate production INPUT strip markup');
   const inputMarkup=source.slice(inputMarkupStart,inputMarkupEnd);
   assert(!inputMarkup.includes('native-input-fx-')&&!inputMarkup.includes('native-input-eq-')&&!inputMarkup.includes('native-input-compressor-')&&!inputMarkup.includes('native-input-delay-')&&!inputMarkup.includes('native-input-drive-')&&!inputMarkup.includes('native-input-reverb-')&&!inputMarkup.includes('native-input-dusk-'),
    'INPUT mixer markup contains no inline input FX/EQ/Compressor/Delay/Drive/Reverb/slot/preset controls');
   for(const id of ['native-input-source','native-input-loop-tap','native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo','native-monitor','native-monitor-level','native-input-meter'])
    assert(inputMarkup.includes(`id="${id}"`),'INPUT mixer keeps router/meter control '+id);
   const panelStart=source.indexOf("const inputFxPanel=document.createElement('div');");
   const panelEnd=source.indexOf("document.getElementById('fx-controls-container').append(inputFxPanel);",panelStart);
   assert(panelStart>=0&&panelEnd>panelStart,'locate input FX panel and Effects Controls placement');
   const panelSource=source.slice(panelStart,panelEnd);
   assert(panelSource.includes("inputFxPanel.id='native-input-fx-panel';"),'input FX panel keeps a stable container id');
   assert(panelSource.includes("inputFxPanel.dataset.fxScope='input';")&&panelSource.includes("inputFxPanel.dataset.inputId='0';"),
    'input FX panel declares input scope and InputId 0');
   assert(panelSource.includes('INPUT 0 — INPUT FX (InputId 0)')&&panelSource.includes('NOT LOOP TRACK FX'),
    'input FX panel header distinguishes input scope from loop track scope');
   const movedIds=['native-input-fx-slot','native-input-eq-enabled','native-input-fx-preset','native-input-fx-preset-name',
    'native-input-fx-preset-save','native-input-fx-preset-rename','native-input-fx-preset-duplicate','native-input-fx-preset-move-up',
    'native-input-fx-preset-move-down','native-input-fx-preset-delete','native-input-eq-reset-flat','native-input-eq-clear-slot',
    'native-input-compressor-enabled','native-input-compressor-preset',
    'native-input-delay-enabled','native-input-delay-preset','native-input-delay-sync',
    'native-input-drive-enabled','native-input-drive-preset',
    'native-input-reverb-enabled','native-input-reverb-preset',
    'native-input-dusk-enabled','native-input-dusk-preset',
    ...inputEqParamIds.map(name=>'native-input-eq-'+name),...inputEqParamIds.map(name=>'native-input-eq-'+name+'-value'),
    ...inputCompressorParamIds.map(name=>'native-input-compressor-'+name),...inputCompressorParamIds.map(name=>'native-input-compressor-'+name+'-value'),
    ...inputDelayParamIds.map(name=>'native-input-delay-'+name),...inputDelayParamIds.map(name=>'native-input-delay-'+name+'-value'),
    ...inputDriveParamIds.map(name=>'native-input-drive-'+name),...inputDriveParamIds.map(name=>'native-input-drive-'+name+'-value'),
    ...inputReverbParamIds.map(name=>'native-input-reverb-'+name),...inputReverbParamIds.map(name=>'native-input-reverb-'+name+'-value'),
    ...inputDuskParamIds.map(name=>'native-input-dusk-'+name),...inputDuskParamIds.map(name=>'native-input-dusk-'+name+'-value')];
   for(const id of movedIds)assert(panelSource.includes(`id="${id}"`),'Effects Controls input panel contains '+id);
   assert(source.includes("const inputCompressorEnabled=inputFxPanel.querySelector('#native-input-compressor-enabled');")&&source.includes("const inputCompressorPreset=inputFxPanel.querySelector('#native-input-compressor-preset');"),
   'input Compressor controls bind inside the Effects Controls input panel');
   assert(source.includes("const inputDelayEnabled=inputFxPanel.querySelector('#native-input-delay-enabled');")&&source.includes("const inputDelayPreset=inputFxPanel.querySelector('#native-input-delay-preset');")&&source.includes("const inputDelaySync=inputFxPanel.querySelector('#native-input-delay-sync');"),
   'input Delay controls bind inside the Effects Controls input panel');
   assert(source.includes("const inputDriveEnabled=inputFxPanel.querySelector('#native-input-drive-enabled');")&&source.includes("const inputDrivePreset=inputFxPanel.querySelector('#native-input-drive-preset');"),
    'input Drive controls bind inside the Effects Controls input panel');
   assert(source.includes("const inputReverbEnabled=inputFxPanel.querySelector('#native-input-reverb-enabled');")&&source.includes("const inputReverbPreset=inputFxPanel.querySelector('#native-input-reverb-preset');"),
    'input Reverb controls bind inside the Effects Controls input panel');
   assert(source.includes("const inputDuskEnabled=inputFxPanel.querySelector('#native-input-dusk-enabled');")&&source.includes("const inputDuskPreset=inputFxPanel.querySelector('#native-input-dusk-preset');"),
    'input Dusk controls bind inside the Effects Controls input panel');
  assert(source.includes("const inputFxSlotSelect=inputFxPanel.querySelector('#native-input-fx-slot');"),
    'input FX controls bind inside the Effects Controls input panel');
   for(const id of ['native-input-fx-slot','native-input-eq-enabled','native-input-eq-reset-flat','native-input-eq-clear-slot','native-input-compressor-enabled','native-input-compressor-preset','native-input-delay-enabled','native-input-delay-preset','native-input-delay-sync','native-input-drive-enabled','native-input-drive-preset','native-input-reverb-enabled','native-input-reverb-preset','native-input-dusk-enabled','native-input-dusk-preset','native-input-fx-preset','native-input-fx-preset-name','native-input-fx-preset-save','native-input-fx-preset-rename','native-input-fx-preset-duplicate','native-input-fx-preset-move-up','native-input-fx-preset-move-down','native-input-fx-preset-delete'])
    assert(!source.includes(`input.querySelector('#${id}')`),'input FX control '+id+' is not bound from the INPUT mixer');
   for(const name of inputEqParamIds){
    assert(!source.includes(`input.querySelector('#native-input-eq-${name}')`),'input EQ parameter '+name+' is not bound from the INPUT mixer');
    assert(!source.includes(`input.querySelector('#native-input-eq-${name}-value')`),'input EQ readout '+name+' is not bound from the INPUT mixer');
   }
   for(const name of inputCompressorParamIds){
    assert(!source.includes(`input.querySelector('#native-input-compressor-${name}')`),'input Compressor parameter '+name+' is not bound from the INPUT mixer');
    assert(!source.includes(`input.querySelector('#native-input-compressor-${name}-value')`),'input Compressor readout '+name+' is not bound from the INPUT mixer');
   }
   for(const name of inputDelayParamIds){
    assert(!source.includes(`input.querySelector('#native-input-delay-${name}')`),'input Delay parameter '+name+' is not bound from the INPUT mixer');
    assert(!source.includes(`input.querySelector('#native-input-delay-${name}-value')`),'input Delay readout '+name+' is not bound from the INPUT mixer');
   }
   for(const name of inputDriveParamIds){
    assert(!source.includes(`input.querySelector('#native-input-drive-${name}')`),'input Drive parameter '+name+' is not bound from the INPUT mixer');
    assert(!source.includes(`input.querySelector('#native-input-drive-${name}-value')`),'input Drive readout '+name+' is not bound from the INPUT mixer');
   }
   for(const name of inputReverbParamIds){
    assert(!source.includes(`input.querySelector('#native-input-reverb-${name}')`),'input Reverb parameter '+name+' is not bound from the INPUT mixer');
    assert(!source.includes(`input.querySelector('#native-input-reverb-${name}-value')`),'input Reverb readout '+name+' is not bound from the INPUT mixer');
   }
   for(const name of inputDuskParamIds){
    assert(!source.includes(`input.querySelector('#native-input-dusk-${name}')`),'input Dusk parameter '+name+' is not bound from the INPUT mixer');
    assert(!source.includes(`input.querySelector('#native-input-dusk-${name}-value')`),'input Dusk readout '+name+' is not bound from the INPUT mixer');
   }
   assert(source.includes("document.getElementById('fx-controls-container').append(inputFxPanel);"),
    'input FX panel is inserted into the existing Effects Controls area');
   assert.equal((source.match(/id="native-input-fx-slot"/g)||[]).length,1,'the slot selector has exactly one production element');
   assert.equal((source.match(/id="native-input-eq-p1Gain"/g)||[]).length,1,'input EQ controls are not duplicated inline');
   assert.equal((source.match(/id="native-input-compressor-threshold"/g)||[]).length,1,'input Compressor controls are not duplicated inline');
   assert.equal((source.match(/id="native-input-compressor-enabled"/g)||[]).length,1,'input Compressor enable exists once only');
   assert.equal((source.match(/id="native-input-delay-time"/g)||[]).length,1,'input Delay controls are not duplicated inline');
   assert.equal((source.match(/id="native-input-delay-enabled"/g)||[]).length,1,'input Delay enable exists once only');
   assert.equal((source.match(/id="native-input-delay-sync"/g)||[]).length,1,'input Delay sync exists once only');
   assert.equal((source.match(/id="native-input-drive-amount"/g)||[]).length,1,'input Drive controls are not duplicated inline');
   assert.equal((source.match(/id="native-input-drive-enabled"/g)||[]).length,1,'input Drive enable exists once only');
   assert.equal((source.match(/id="native-input-drive-preset"/g)||[]).length,1,'input Drive preset exists once only');
   assert.equal((source.match(/id="native-input-reverb-volume"/g)||[]).length,1,'input Reverb controls are not duplicated inline');
   assert.equal((source.match(/id="native-input-reverb-enabled"/g)||[]).length,1,'input Reverb enable exists once only');
   assert.equal((source.match(/id="native-input-reverb-preset"/g)||[]).length,1,'input Reverb preset exists once only');
   assert.equal((source.match(/id="native-input-dusk-time"/g)||[]).length,1,'input Dusk controls are not duplicated inline');
   assert.equal((source.match(/id="native-input-dusk-enabled"/g)||[]).length,1,'input Dusk enable exists once only');
   assert.equal((source.match(/id="native-input-dusk-preset"/g)||[]).length,1,'input Dusk preset exists once only');
  }
  {
   const equalizer=fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8');
   const blockStart=equalizer.indexOf('        // FX_SCOPE_UI_BEGIN');
   const blockEnd=equalizer.indexOf('        // FX_SCOPE_UI_END',blockStart);
   assert(blockStart>=0&&blockEnd>blockStart,'locate production FX scope controller');
   const scopeBlock=equalizer.slice(equalizer.indexOf('\n',blockStart)+1,blockEnd);
   const selectStart=equalizer.indexOf('        const select=id=>{');
   const selectEnd=equalizer.indexOf('        };',selectStart)+10;
   assert(selectStart>=0&&selectEnd>selectStart,'locate production FX track selector');
   const selectBlock=equalizer.slice(selectStart,selectEnd);
   const classList=()=>{const set=new Set();return {add:c=>set.add(c),remove:c=>set.delete(c),toggle:(c,on)=>{if(on)set.add(c);else set.delete(c);},contains:c=>set.has(c)};};
   const makeButton=()=>{const listeners={};return {style:{},dataset:{},classList:classList(),attrs:{},textContent:'',id:'',parent:null,
    addEventListener(type,fn){(listeners[type]??=[]).push(fn);},click(){(listeners.click??[]).forEach(fn=>fn());},
    setAttribute(name,value){this.attrs[name]=value;},remove(){if(this.parent){const index=this.parent.children.indexOf(this);if(index>=0)this.parent.children.splice(index,1);this.parent=null;}}};};
   const tabs={children:[],append(element){element.parent=this;this.children.push(element);}};
   const panel={id:'native-input-fx-panel',style:{display:'none'}};
   const moduleElement={id:'native-eq-module',style:{display:''}};
   const otherElement={id:'native-reverb-module',style:{display:''}};
   const container={children:[panel,moduleElement,otherElement]};
   const document={createElement(tag){assert.equal(tag,'button');return makeButton();},getElementById(id){return id==='native-input-fx-panel'?panel:null;}};
   const rpcCalls=[];
   const context={document,tabs,container,drag:null,dirty:false,curve:null,curveKey:'',serial:0,alive:true,track:0,
    selectionSequence:0,selectionPending:false,selectionFence:0,notify:()=>{},
    rpc:request=>{rpcCalls.push(request);return Promise.resolve({ok:true,revision:1});}};
   vm.createContext(context);
   vm.runInContext(scopeBlock+'\n'+selectBlock+`
    let renderCalls=0;
    function render(){++renderCalls;applyScope();}
    this.__fxScope={select,selectInput,syncInputTabs,applyScope,state:()=>({track,inputId,dirty,renderCalls}),setDrag:value=>{drag=value;}};`,context);
   const api=context.__fxScope;
   assert.equal(tabs.children.length,20,'twenty original loop tabs are created unchanged');
   assert(tabs.children.every(button=>button.textContent.startsWith('Loop ')),'loop tabs keep their original labels');
   api.syncInputTabs({mixer:{inputs:[]}});api.applyScope();
   assert.equal(tabs.children.length,20,'no input tab exists without an actual input');
   assert(tabs.children[0].classList.contains('active')&&container.children[0].style.display==='none'&&moduleElement.style.display==='',
    'empty input list keeps track scope visible and input panel hidden');
   api.syncInputTabs({mixer:{inputs:[{inputId:0,sourceMode:'stereo'}]}});api.applyScope();
   assert.equal(tabs.children.length,21,'one actual InputId 0 creates one Effects Controls input tab');
   const inputTab=tabs.children[20];
   assert.equal(inputTab.id,'native-fx-tab-input-0','input tab has a stable ID');
   assert.equal(inputTab.textContent,'INPUT 0','input tab label identifies the actual input');
   assert.equal(inputTab.dataset.fxScope,'input');assert.equal(inputTab.dataset.inputId,'0');
   assert(inputTab.title.includes('InputId 0')&&inputTab.title.includes('not Loop track FX'),'input tab title distinguishes input and track scope');
   assert.equal(inputTab.attrs['aria-label'],'InputId 0 input effects controls','input tab keeps a scope-labelled accessible name');
   api.syncInputTabs({mixer:{inputs:[{inputId:0,sourceMode:'mono-left'}]}});api.applyScope();
   assert.equal(tabs.children.length,21,'unchanged actual input list does not duplicate the input tab');
   assert(tabs.children[20]===inputTab,'repeated snapshots keep the same input tab element');
   const state=()=>JSON.parse(JSON.stringify(api.state()));
   inputTab.click();
   assert.deepEqual(state(),{track:0,inputId:0,dirty:true,renderCalls:1},'selecting the input tab enters input scope without changing the selected loop track');
   assert.equal(rpcCalls.length,0,'input tab selection sends no native midiConfig request');
   assert.equal(panel.style.display,'block','selected input tab shows the input FX panel');
   assert.equal(moduleElement.style.display,'none','selected input tab hides loop track effect modules');
   assert.equal(otherElement.style.display,'none','selected input tab hides all other loop track effect modules');
   assert(inputTab.classList.contains('active')&&!tabs.children[0].classList.contains('active'),
    'input tab becomes the only active Effects Controls tab');
   api.selectInput(99);
   assert.deepEqual(state(),{track:0,inputId:0,dirty:true,renderCalls:1},'unknown input tab selection is ignored');
   api.setDrag({});
   api.selectInput(0);
   assert.equal(api.state().renderCalls,1,'drag blocks input tab switching like track selection');
   api.setDrag(null);
   api.select(3);
   assert.deepEqual({track:api.state().track,inputId:api.state().inputId,renderCalls:api.state().renderCalls},{track:3,inputId:null,renderCalls:2},
    'selecting a loop tab leaves input scope and restores the loop track');
   assert.deepEqual(JSON.parse(JSON.stringify(rpcCalls)),[{operation:'midiConfig',action:'eqTrack',track:3}],
    'loop tab selection keeps the existing native eqTrack routing request');
   assert.equal(panel.style.display,'none','track scope hides the input FX panel');
   assert.equal(moduleElement.style.display,'','track scope shows the track effect modules');
   assert.equal(otherElement.style.display,'','track scope shows all track effect modules');
   assert(!inputTab.classList.contains('active')&&tabs.children[3].classList.contains('active')&&!tabs.children[0].classList.contains('active'),
    'track tab selection activates exactly the chosen loop tab');
   inputTab.click();
   assert.equal(api.state().inputId,0);
   api.syncInputTabs({mixer:{inputs:[]}});api.applyScope();
   assert.equal(api.state().inputId,null,'removing the selected actual input returns to track scope');
   assert.equal(tabs.children.length,20,'removing the actual input removes its Effects Controls tab');
   assert(panel.style.display==='none'&&moduleElement.style.display===''&&tabs.children[3].classList.contains('active'),
    'input removal restores track scope visibility and selected loop tab');
   console.log('PASS: Effects Controls input tab/scope controller creates tabs from actual inputs only, hides track modules in input scope, sends no selection request and restores track scope');
  }
  console.log('PASS: input FX slot/EQ/preset controls live only in the Effects Controls input panel, not inline in the INPUT mixer strip');
  console.log('PASS: native INPUT strip controls/meters bridge request shapes, snapshot refresh, focused-slider ownership and dBFS/clip display');
  console.log('PASS: unmonitored non-muted input shows a persistent recorded-input warning and master capture indicator while master recording is active');
 })().catch(error=>{console.error(error);process.exitCode=1;});
}
