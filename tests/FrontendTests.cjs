const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const root=path.resolve(__dirname,'..');
require('./TapTempoControllerTests.cjs');
require('./InputDrivePresetRejection.cjs');
require('./MasterRecordUiTests.cjs');

function flattenSelectOptions(select,out=[]){
 for(const child of select.children||[]){
  if(child&&Array.isArray(child.children)&&child.children.length>0)flattenSelectOptions(child,out);
  else if(child)out.push(child);
 }
 return out;
}
require('./FxNavigationTests.cjs');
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
 owner.choose(2,state,a,11);assert(owner.owns(2,state,11),'explicit source epoch owns repeat intent outside loop-track epochs');assert(!owner.owns(2,state,12),'changed explicit revision releases repeat intent');owner.clear();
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
const keyboard=new keyboardContext.window.AionPerformance({track:()=>({}),action:i=>events.push(['action',i]),hold:i=>events.push(['hold',i]),mode:m=>events.push(['mode',m]),sus:()=>events.push(['sus']),stop:()=>events.push(['stop']),retrigger:()=>events.push(['retrigger']),halfSpeed:()=>events.push(['half']),history:redo=>events.push(['history',redo]),multiply:()=>events.push(['multiply']),metronome:()=>events.push(['metronome'])},{set:fn=>{callbacks.set(++timerId,fn);return timerId;},clear:id=>callbacks.delete(id)});
const key=(code,key,extra={})=>({code,key,target:{tagName:'BODY'},preventDefault(){},...extra});
keyboard.down(key('Digit1','1'));assert.deepEqual(events.pop(),['action',0]);
keyboard.down(key('Digit1','1',{repeat:true}));assert.equal(events.length,0);
keyboard.up(key('Digit1','!'));assert.equal(callbacks.size,0);
keyboard.down(key('Digit0',')',{shiftKey:true}));assert.deepEqual(events.pop(),['action',19]);
[...callbacks.values()][0]();assert.deepEqual(events.pop(),['hold',19]);
keyboard.up(key('Digit0','0'));assert.equal(callbacks.size,0);
for(const e of [key('Equal','+'),key('Minus','-'),key('NumpadMultiply','*'),key('Space',' '),key('Slash','/'),key('KeyH','h')])keyboard.down(e);
assert.deepEqual(events.splice(0),[['mode','overdub'],['mode','substitute'],['sus'],['stop'],['retrigger'],['half']]);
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

// Original '*' Global SUS runs after the generic repeat guard, independently of OD/SUB.
{
 const original=fs.readFileSync(path.join(root,'resources/ui/main.js'),'utf8');
 const start=original.indexOf('static handleKeyboardPress('),end=original.indexOf('\n    }',start)+6;assert(start>=0);
 const method=name=>{const s=original.indexOf('static '+name+'('),e=original.indexOf('\n    }',s)+6;assert(s>=0);return original.slice(s,e);};
 let expected=[],actual=[],cases=0;
 const oracle={document:{getElementById:()=>null},SAMPLER_HOTKEYS:[],state:{listeningForInput:{active:false},midiLearn:{active:false},keyMapping:{kbd:new Array(30).fill(null).concat(['+','-','*'])},globalOverdubMode:false,globalSubstituteMode:false,globalSusMode:false}};
 vm.createContext(oracle);
 vm.runInContext(`class App{${original.slice(start,end)}};App.toggleGlobalOverdub=()=>calls.push('overdub');App.toggleGlobalSubstitute=()=>calls.push('substitute');App.toggleGlobalSus=()=>calls.push('sus');globalThis.dispatch=e=>App.handleKeyboardPress(e);`,oracle);
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),native);
 const keyboard=new native.window.AionPerformance({track:()=>null,mode:m=>actual.push(m),sus:()=>actual.push('sus')});
 const targets=[{tagName:'BODY'},{tagName:'INPUT',type:'text'},{tagName:'TEXTAREA'},{tagName:'SELECT'},...['range','checkbox','radio','button','file','submit','reset','number'].map(type=>({tagName:'INPUT',type}))];
 for(const [od,sub] of [[false,false],[true,false],[false,true],[true,true]])for(const target of targets)for(const repeat of [false,true])for(const flags of [{},{shiftKey:true},{ctrlKey:true},{metaKey:true},{altKey:true}]){
  let originalPrevented=0,nativePrevented=0;expected=[];actual=[];oracle.calls=expected;oracle.state.globalOverdubMode=od;oracle.state.globalSubstituteMode=sub;oracle.state.globalSusMode=false;
  const event={code:'NumpadMultiply',key:'*',target,repeat,...flags};
  oracle.dispatch({...event,preventDefault(){++originalPrevented;}});keyboard.down({...event,preventDefault(){++nativePrevented;}});
  assert.deepEqual(actual,expected,'Original * routing '+JSON.stringify({od,sub,target,repeat,flags}));assert.equal(nativePrevented,originalPrevented,'Original * preventDefault');++cases;
 }
 keyboard.down({code:'NumpadMultiply',key:'*',target:{tagName:'DIV',isContentEditable:true},preventDefault(){}});assert.equal(actual.length,0,'Native editable-content guard');
 // The original SUS toggle never clears OD or SUB (unlike OD/SUB themselves).
 const real={document:{getElementById:()=>null},UIManager:{updateStatus(){}},state:{globalOverdubMode:true,globalSubstituteMode:false,globalSusMode:false}};
 vm.createContext(real);vm.runInContext(`class App{${method('toggleGlobalSus')}${method('updateModeIndicators')}};globalThis.App=App;`,real);
 real.App.toggleGlobalSus();assert(real.state.globalSusMode&&real.state.globalOverdubMode,'SUS toggles independently of OD');
 real.App.toggleGlobalSus();assert(!real.state.globalSusMode&&real.state.globalOverdubMode,'SUS toggles back independently');
 console.log(`PASS: ${cases} unchanged original * Global SUS focus/repeat/Shift/modifier/OD-SUB routing cases`);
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
 const masterInput=controller.slice(controller.indexOf('        function createLiveMixer('), controller.indexOf('        function createLiveDroneCard('));
 const unavailableStrips=controller.slice(controller.indexOf('        function bindLiveDroneStrip('), controller.indexOf('        function syncLiveMixerInventory('));
 assert(!masterInput.includes("setAttribute('aria-disabled','true')"),'Master/Input LIVE meters stay active, not placeholders');
 assert((masterInput.match(/meter\.removeAttribute\('aria-disabled'\)/g)||[]).length===3,'Master/Input/Loop LIVE creation removes placeholder state');
 assert(controller.includes("liveMasterRow.meter.removeAttribute('aria-disabled')"),'LIVE master refresh keeps removing placeholder state');
 assert(unavailableStrips.includes('Drone output metering is not available in the native build')&&unavailableStrips.includes('Sampler output metering is not available in the native build'),'Unsupported drone/sampler LIVE meters stay truthfully unavailable');
 assert(!controller.includes('container.querySelector(\'.live-mixer-console\').firstElementChild.remove()'),'Master strip is retained in the LIVE console');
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
 for(const [id,target] of [['native-input-trim',179],['native-input-fader',180],['native-input-pan',181],['native-input-mute',182],['native-input-solo',183]]){assert.equal(native.window.AionMidiLearnTarget(id),target,'INPUT strip shares the mapping UI');assert.equal(native.window.AionMidiSliderTarget(id),target);}
 for(const id of ['native-input-source','native-input-loop-tap','native-monitor-level','native-input-trim-value'])assert.equal(native.window.AionMidiLearnTarget(id),-1,'Unported INPUT controls stay excluded');
 console.log('PASS: direct MIDI Learn routing for 20 original main action buttons, 60 slider aliases and five INPUT strip controls; unsupported targets excluded');
}
// INPUT strip status reuses the shared mapping renderer without new controls.
{
 const native={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/midi.js'),'utf8'),native);
 const ids=['native-input-trim','native-input-fader','native-input-pan','native-input-mute','native-input-solo'];
 const nodes=Object.fromEntries(ids.map(id=>[id,{style:{},title:''}]));
 let cases=0;
 for(let target=179;target<184;++target)for(const bound of [false,true]){
  const midi={learnTarget:target,bindings:new Array(184).fill(0)};midi.bindings[target]=bound?82:0;
  native.window.AionMidiInputStatus(midi,{getElementById:id=>nodes[id]});
  for(const [offset,id] of ids.entries()){
   assert.equal(nodes[id].style.outline,target===179+offset?'2px solid #f0f':'','INPUT Learn outline');
   assert(nodes[id].title.startsWith('Right-click: learn MIDI'));
   assert.equal(nodes[id].title.includes('CC 20'),bound&&target===179+offset,'INPUT binding detail belongs to its own control');
  }
  ++cases;
 }
 console.log('PASS: INPUT strip status outline/title across '+cases+' learn/bound cases, no new visible controls');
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

// Live panic wiring: the shared original header button cancels local held
// gestures/deferred work and sends one immediate native panic command without
// waiting behind a busy scheduler. Repeated clicks each reach native priority.
(async()=>{
 const code=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 assert(code.includes("document.querySelector('#mod-menu [onclick=\"panic()\"]')"),'native adapter selects the original header panic button');
 assert(/panicButton\.addEventListener\('click', panicSession\)/.test(code),'original panic button is wired to the immediate session');
 assert(/if\(panicButton\)panicButton\.disabled=!snapshot\?\.audioReady/.test(code),'panic availability ignores busy queues and follows audio readiness');
 const begin=code.indexOf('        const panicSession=()=>{'),end=code.indexOf('        stopAll.addEventListener',begin);
 assert(begin>=0&&end>begin,'locate production live panic handler');
 const events=[],calls=[],notices=[];
 const ctx={alive:true,pending:null,busy:true,error:'old',mergeNotice:{cancel:()=>events.push('merge')},
  stutter:{cancel:()=>events.push('stutter')},keyboard:{cancel:()=>events.push('keyboard')},
  releaseCapturedPointers:()=>events.push('pointers'),
  scheduler:{enqueue:(fn,opts)=>events.push('enqueue:'+JSON.stringify(opts)),pump:()=>events.push('pump')},
  notify:message=>notices.push(String(message)),refresh:()=>events.push('refresh'),
  rpc:request=>{calls.push(JSON.parse(JSON.stringify(request)));return Promise.resolve({ok:true});}};
 ctx.pending={reject:error=>events.push('rejected:'+error.message)};
 vm.createContext(ctx);
 vm.runInContext(code.slice(begin,end)+'\nglobalThis.runPanic=panicSession;',ctx);
 ctx.runPanic();
 assert.equal(ctx.pending,null,'panic clears the in-flight pending action');
 assert.equal(ctx.busy,false,'panic releases the busy action lock immediately');
 assert.equal(ctx.error,'','panic clears stale status before response');
 assert.deepEqual(events.slice(0,7),['merge','stutter','keyboard','pointers','rejected:Panic interrupted the pending action','enqueue:{"stop":true}','pump'],'panic cancels every local gesture and preserves only metadata labels through stop queue');
 assert.deepEqual(calls,[{operation:'panic'}],'panic dispatches the native priority command synchronously even if the scheduler was busy');
 ctx.runPanic();
 assert.deepEqual(calls,[{operation:'panic'},{operation:'panic'}],'repeated panic clicks each dispatch immediately');
 for(let i=0;i<8;++i)await Promise.resolve();
 assert.equal(notices.length,0,'successful panic leaves no stale error');
 console.log('PASS: original header panic button cancels local gestures and dispatches immediate native panic outside the busy scheduler');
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
    get firstChild(){return el.children[0]||null;},
    append(...nodes){for(const node of nodes){node.parentNode=el;el.children.push(node);}},
    appendChild(node){el.append(node);return node;},
    removeChild(node){const index=el.children.indexOf(node);if(index>=0)el.children.splice(index,1);return node;},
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

// Shared regular-effect catalog, explicit target adapters and shared input panels.
{
 const read=name=>fs.readFileSync(path.join(root,'resources/native',name),'utf8');
 const looper=read('looper.js');
 const catalogScope={window:{}};vm.runInNewContext(read('equalizer.js'),catalogScope);
 const catalog=catalogScope.window.AionEffectCatalog;
 assert(Array.isArray(catalog)&&catalog.length===11,'one shared regular-effect catalog');
 assert.deepEqual(JSON.parse(JSON.stringify(catalog.map(entry=>[entry.key,entry.backend,entry.letter,entry.panel]))),[

  ['eq','native:eq','Q','AionEqualizerPanel'],
  ['compressor','native:compressor','C','AionCompressorPanel'],
  ['arpDelay','native:arpDelay','A','AionArpPanel'],
  ['drive','native:drive','T','AionDrivePanel'],
  ['fuzz','native:fuzz','F','AionDrivePanel'],
  ['overdrive','native:overdrive','O','AionDrivePanel'],
  ['delay','native:delay','D','AionDelayPanel'],
  ['reverb','native:reverb','B','AionReverbPanel'],
  ['dusk','native:dusk','K','AionDuskPanel'],
  ['zigZ','native:zigZ','Z','AionZigZPanel'],
  ['griz','native:griz','G','AionGrizPanel']
 ],'shared catalog keeps stable backend/letter/panel identities');
 assert.deepEqual(JSON.parse(JSON.stringify(catalog.map(entry=>[entry.toggle,entry.color]))),[
  ['eQ','#4fd'],['Comp','lightgreen'],['Arpd','#e0f'],['disTr','yellow'],['Fuzz','orange'],['Odrv','red'],['Dlay','green'],['revB','lightblue'],['dusK','SlateBlue'],['zigZ','#ff00ff'],['Griz','gray']
 ],'shared catalog carries the regular loop-track toggle labels and colours');
 assert(!catalog.some(entry=>entry.key==='reverse'||entry.letter==='R'),'input/regular catalog excludes loop-only Reverse');
 {
  const trackFx=catalogScope.window.AionTrackFx;
  assert(trackFx&&trackFx.defaultChainOrder==='QCATFODBVKZG','shared track metadata exposes the loop default order');
  const trackIndex=trackFx.index(trackFx.trackSupportedLetters);
  assert.deepEqual([...trackIndex.keys()].sort(),['B','C','D','F','G','K','O','Q','T','Z'],'single supported-set builder covers every regular target');
  assert.equal(trackFx.defaultOrder(trackIndex),'QCTFODBKZG','sampler default order derives from shared loop default and supported letters');
  assert.equal(trackFx.defaultOrder(),'QCATFODBVKZG','default order helper retains the shared loop default when unfiltered');
  for(const meta of trackIndex.values()){
   const loop=catalog.find(entry=>entry.letter===meta.letter)||(meta.letter==='O'?trackFx.overdrive:null);
   assert(loop,'loop reference entry exists for '+meta.letter);
   assert.equal(meta.letter,loop.letter);
   assert.equal(meta.backend,loop.backend);
   assert.equal(meta.color,loop.color);
   assert.equal(meta.toggle,loop.toggle);
   assert.equal(meta.panelKey,meta.letter==='O'?'drive':loop.key);
   assert.equal(trackFx.schemaName(meta),meta.letter==='T'?'distortion':meta.letter==='O'?'overdrive':meta.letter==='F'?'fuzz':meta.key);
   assert.equal(trackFx.driveIndex(meta),meta.letter==='T'?0:meta.letter==='O'?1:meta.letter==='F'?2:undefined);
  }
  const catalogOverdrive=catalog.find(entry=>entry.letter==='O');
  assert.deepEqual(JSON.parse(JSON.stringify(trackFx.index('O',[]).get('O'))),JSON.parse(JSON.stringify(trackIndex.get('O'))),
   'fallback Overdrive metadata retains the single catalog backend/fields');
  assert.equal(trackFx.index('O',[]).get('O').backend,catalogOverdrive.backend);
  assert(looper.includes('window.AionTrackFx.fullPresetEntries(fullSource,'),'drone full-preset options reuse the shared helper');
  assert.equal(trackFx.ordered('OCQ',trackIndex).join(''),'OCQ');
  assert.deepEqual(Array.from(trackFx.orderedCatalog(catalog).map(meta=>meta.letter)),['Q','C','A','T','F','O','D','B','K','Z','G'].filter(letter=>catalog.some(meta=>meta.letter===letter)));
  const orderPattern=trackFx.orderPattern(catalog,11);
  assert(orderPattern.test('QCDT')&&orderPattern.test('QCATFODBKZG')&&!orderPattern.test('QCATFODBKZGQ')&&!orderPattern.test('R'));
  assert.equal((looper.match(/window\.AionTrackFx\.createAdapter\(/g)||[]).length,2,'drone and sampler share one regular-track adapter factory');
  assert(!looper.includes('const sameDroneChain')&&!looper.includes('const sameSamplerChain'),'drone and sampler do not keep duplicate revision queues');
  assert(!looper.includes("'shimmer-hall'"),'looper consumes the shared reverb preset list instead of duplicating it');
  assert(read('reverb.js').includes('window.AionReverbPresetNames=presets'),'reverb exports the single preset list');
 }
 const drumsPreset=catalogScope.window.AionEqPresetValues('Drums');
 assert(drumsPreset&&drumsPreset.lcFreq===30&&drumsPreset.p1Gain===-4&&drumsPreset.hcFreq===18000&&drumsPreset.p2Freq===500,'shared EQ preset values match native EQ_PRESETS overlay');
 assert.equal(catalogScope.window.AionEqPresetValues('Unknown'),null,'unknown shared EQ preset is rejected');
 for(const [file,factory] of [['equalizer.js','AionEqualizerPanel'],['compressor.js','AionCompressorPanel'],['delay.js','AionDelayPanel'],['drive.js','AionDrivePanel'],['reverb.js','AionReverbPanel'],['dusk.js','AionDuskPanel'],['zigz.js','AionZigZPanel'],['griz.js','AionGrizPanel']]){
  const text=read(file);
  assert(text.includes(`window.${factory}=({target`),file+' exports target-aware regular panel factory');
  for(const token of ['target.kind','target.state','target.dispatch','target.identity','target.label','target.ready'])
   assert(text.includes(token),file+' accepts the shared target adapter fields ('+token+')');
 }
 assert(looper.includes('const inputFxCatalog=window.AionEffectCatalog;'),'looper consumes the shared catalog');
 assert(!/const\s+inputFxCatalog\s*=\s*\[/.test(looper),'looper does not clone a second effect catalog');
 assert(!looper.includes('createInputFxLayout'),'rejected input-only layout helper is gone');
 assert(looper.includes('window.AionCreateEffectPanel({key:meta.panelKey||meta.key,target,rpc,current:()=>snapshot,notify})'),'input panels are provisioned from shared regular panel factories');
 assert(looper.includes('function createInputFxTarget(meta,slot)'),'input placement target adapter is explicit');
 assert(looper.includes("kind:'input'")&&looper.includes('inputId:0,slot,backend'),'input target adapter carries inputId and slot');
 assert(looper.includes('expectedBackend:backend,...fields'),'input target edits carry the expected backend placement guard');
 for(const legacy of ['id="native-input-fx-slot"','id="native-input-eq-','id="native-input-compressor-','id="native-input-delay-','id="native-input-drive-','id="native-input-reverb-','id="native-input-dusk-','id="native-input-eq-reset-flat"','id="native-input-eq-clear-slot"'])
  assert(!looper.includes(legacy),'input-only control markup removed: '+legacy);
 const stripStart=looper.indexOf('const inputFxStrip=document.createElement');
 const stripEnd=looper.indexOf("input.querySelector('.input-track-row",stripStart);
 assert(stripStart>=0&&stripEnd>stripStart,'locate input strip toolbar');
 const stripSource=looper.slice(stripStart,stripEnd);
 for(const id of ['native-input-fx-open','native-input-fx-chain','native-input-chain-preset','native-input-fx-preset','native-input-fx-links'])
  assert(stripSource.includes(`id="${id}"`),'input strip markup carries '+id);
 assert(!stripSource.includes('native-input-fx-active-count'),'no bespoke active-count control is added to the regular input FX toolbar');
 assert(stripSource.includes("inputFxStrip.className='input-fx-strip loop-track-fx-toolbar'")&&stripSource.includes('class="loop-track-fx-group"'),'input strip reuses the regular loop-track FX toolbar/group structure');
 assert(stripSource.includes('class="input-fx-links loop-track-fx-group"'),'regular effect-letter row lives on the actual input strip');
 assert(stripSource.includes('id="native-input-fx-mixin-link"')&&stripSource.includes('class="mixin-link"'),'input strip carries the regular mixin-time link');
 assert(stripSource.includes('id="native-input-fx-chain"')&&stripSource.includes('maxlength="256"')&&!stripSource.includes('maxlength="4"'),'editable input FX chain field is never silently truncated to four characters');
 assert(stripSource.includes('aria-label="Load Complete Input FX Preset"')&&stripSource.includes('<option value="">FULL PRESET</option>'),'input FULL PRESET selector mirrors loop-track semantics');
 assert(stripSource.includes('aria-label="Apply Input FX Preset"')&&stripSource.includes('<option value="">CHAIN PRESET</option>'),'input CHAIN PRESET selector mirrors loop-track semantics');
 assert(looper.includes('.input-fx-active-count[data-enabled="true"]{color:#0f0}'),'input FX active count uses the existing active-state colour');
 const panelStart=looper.indexOf('const inputFxPanel=document.createElement');
 const panelEnd=looper.indexOf("document.getElementById('fx-controls-container').append(inputFxPanel)",panelStart);
 assert(panelStart>=0&&panelEnd>panelStart,'locate input scope panel');
 const panelSource=looper.slice(panelStart,panelEnd);
 assert(panelSource.includes('id="native-input-fx-panels"')&&panelSource.includes('class="input-fx-panels"'),'input scope panel hosts shared regular effect panels');
 assert(panelSource.includes('class="input-fx-scope-chain-preset"'),'input scope panel carries a chain preset selector row');
 assert(panelSource.includes('id="native-input-fx-scope-chain-preset"')&&panelSource.includes('aria-label="Input 0 FX scope chain preset"'),'input scope panel chain preset selector has a stable unique ID and accessible label');
 assert(panelSource.includes('<option value="">CHAIN PRESET</option>'),'input scope chain preset selector keeps the strip placeholder');
 assert(!stripSource.includes('native-input-fx-scope-chain-preset'),'input scope chain preset selector is distinct from the strip selector');
 assert(panelSource.includes('INPUT 0 \u2014 EFFECTS CONTROLS')&&!panelSource.includes('NOT LOOP TRACK FX'),'input uses the common Effects Controls interface');
  assert(panelSource.includes('<button type="button" id="native-input-fx-scope-active-count" class="input-fx-active-count" aria-label="Input 0 FX scope active placements"></button>'),'input scope panel header active-placement summary is a keyboard-accessible button');
  {
   // Input FX help/title advertise the shared catalog, never a stale list that
   // omits a supported regular effect or offers loop-only Reverse.
   const textStart=looper.indexOf('const inputFxSharedCatalog=window.AionEffectCatalog;');
   const textEnd=looper.indexOf('const inputFxPanel=document.createElement',textStart);
   assert(textStart>=0&&textEnd>textStart,'locate catalog-derived input FX help/title text');
   const titleStart=looper.indexOf('function inputFxChainTitle(catalog)');
   const titleEnd=looper.indexOf('\n',titleStart);
   assert(titleStart>=0&&titleEnd>titleStart,'locate catalog-derived input FX chain title helper');
   const advertised=vm.runInNewContext(`(()=>{${looper.slice(textStart,textEnd)}
${looper.slice(titleStart,titleEnd)}
    return {letters:inputFxSharedLetters,help:inputFxSharedHelp,example:inputFxSharedChainExample,title:inputFxChainTitle(inputFxSharedCatalog)};})()`,{window:{AionEffectCatalog:catalog}});
   const titleLetters=advertised.title.match(/Manual FX Chain — ([^,]+),/)?.[1].split('/')??[];
   for(const entry of catalog)
    assert(advertised.letters.includes(entry.letter)&&advertised.help.includes(`${entry.letter} (${entry.name})`)&&titleLetters.includes(entry.letter),'input FX help/title advertises shared catalog effect '+entry.letter);
   assert(!advertised.letters.includes('R')&&!/\bR\s*\(/.test(advertised.help)&&!titleLetters.includes('R'),'input FX help/title never advertises loop-only Reverse');
   assert(panelSource.includes('${inputFxSharedHelp}'),'input FX help paragraph uses the catalog-derived list');
   assert(stripSource.includes('placeholder="${inputFxSharedChainExample}"')&&stripSource.includes('title="${inputFxChainTitle(window.AionEffectCatalog)}"'),'input FX chain field placeholder/title use catalog-derived text');
   assert(looper.includes(':inputFxChainTitle(inputFxCatalog);'),'live chain-field title refresh keeps the catalog-derived text');
  }
  assert(looper.includes("if(placed)openInputFxTarget(inputFxPanelsBySlot.get(placed.slot));"),'letter links share the input FX navigation helper; unplaced effects stay non-navigable');
  assert(looper.includes('inputFxOpen.addEventListener(\'click\',()=>openInputFxTarget(null));'),'FX button shares the input FX navigation helper');
  assert(looper.includes('bindInputFxSummaryControls([inputFxScopeActiveCount]);'),'the scope active-placement summary binds the shared navigation control');
  assert(looper.includes("inputFxChainPreset.addEventListener('change',()=>selectInputFxChainPreset(inputFxChainPreset));"),'strip chain preset selector uses the shared chain preset choice handler');
  assert(looper.includes("inputFxScopeChainPreset.addEventListener('change',()=>selectInputFxChainPreset(inputFxScopeChainPreset));"),'scope chain preset selector reuses the strip chain preset choice handler');
  assert(looper.includes('button.input-fx-active-count{background:transparent;border:0;padding:0;font-family:inherit;cursor:pointer;text-decoration:underline dotted}'),'summary buttons are visibly actionable');
  assert(looper.includes('button.input-fx-active-count:focus-visible{outline:1px solid currentColor;outline-offset:2px}'),'summary buttons expose keyboard focus');
  {
   // Model host initialization: the document-wide preview disable runs first,
   // then the production enable list runs. Both summary controls must become
   // actionable through that existing path; unrelated controls stay disabled.
   const disableText="document.querySelectorAll('button,input,select,textarea').forEach(e => {e.disabled=true; e.title='Unavailable in this preview';});";
   const disableStart=looper.indexOf(disableText);
   const enableStart=looper.indexOf('const enable = element =>',disableStart);
   const enableEnd=looper.indexOf('].forEach(enable);',enableStart);
   assert(disableStart>=0&&enableStart>disableStart&&enableEnd>enableStart,'locate host initialization disable/enable path');
   const listStart=looper.lastIndexOf('[',enableEnd);
   assert(listStart>enableStart,'locate production enable list');
   const enableNames=looper.slice(listStart+1,enableEnd).split(',').map(name=>name.trim()).filter(Boolean);
   assert(enableNames.every(name=>/^[A-Za-z_$][\w$]*$/.test(name)),'enable list carries control identifiers');
   for(const name of ['inputFxScopeActiveCount','inputFxScopeChainPreset'])
    assert(enableNames.includes(name),name+' is explicitly enabled after the host preview disable');
   assert(!enableNames.includes('inputFxActiveCount'),'the removed strip active-count control is not enabled');
   const ariaLabels={inputFxScopeActiveCount:'Input 0 FX scope active placements'};
   const makeControl=name=>({disabled:false,title:'',textContent:name,getAttribute:key=>key==='aria-label'?(ariaLabels[name]||''):null});
   const controls={};
   for(const name of enableNames)controls[name]=makeControl(name);
   const unrelated=makeControl('unrelated');
   const all=[...Object.values(controls),unrelated];
   const initContext={document:{querySelectorAll:()=>all},...controls};
   vm.createContext(initContext);
   vm.runInContext(looper.slice(disableStart,looper.indexOf('\n',disableStart)),initContext);
   for(const control of all)assert.equal(control.disabled,true,'host preview disable marks every control disabled');
   vm.runInContext(looper.slice(enableStart,enableEnd)+'].forEach(enable);',initContext);
   for(const name of ['inputFxScopeActiveCount']){
    assert.equal(controls[name].disabled,false,name+' summary is actionable after host initialization');
    assert.equal(controls[name].title,ariaLabels[name],name+' summary keeps its accessible title after enable');
   }
   assert.equal(unrelated.disabled,true,'unrelated controls are not re-enabled by the input FX summary fix');
   assert.equal(unrelated.title,'Unavailable in this preview','unrelated control preview title is preserved');
  }
 assert(panelSource.includes('id="native-input-fx-preset-name"')&&panelSource.includes('id="native-input-fx-preset-save"'),'input FX-only preset library remains available');
 const provision=read('equalizer.js');
 const provisionScope={window:{}};vm.runInNewContext(provision,provisionScope);
 let received=null;provisionScope.window.AionReverbPanel=options=>{received=options;return {ok:true};};
 const provisioned=provisionScope.window.AionCreateEffectPanel({key:'reverb',target:'input-target',rpc:'rpc',current:'current',notify:'notify'});
 assert(provisioned.ok&&received.target==='input-target'&&received.rpc==='rpc'&&received.current==='current');
 assert.throws(()=>provisionScope.window.AionCreateEffectPanel({key:'reverse'}),/Unknown regular effect panel/);
 console.log('PASS: shared regular-effect catalog, target-aware panel provisioning and input strip/scope markup reuse the same components without a cloned catalog or input-only sliders');
}

// Native INPUT strip controls and meters: production bridge request shapes and
// production snapshot/update logic, including focused-slider ownership.
(async()=>{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const sendStart=source.indexOf('        async function sendMixer(');
 const sendEnd=source.indexOf('        inputSource.addEventListener',sendStart);
 const intentStart=source.indexOf('        const inputFxCatalog=window.AionEffectCatalog;');
 const intentEnd=source.indexOf('        async function applyInputFxOrder(',intentStart);
 const orderEnd=source.indexOf('        inputFxOpen.addEventListener',intentStart);
 const pollStart=source.indexOf('        async function poll() {');
 const pollEnd=source.indexOf("        window.addEventListener('pagehide'",pollStart);
 assert(sendStart>=0&&sendEnd>sendStart,'locate production sendMixer');
 assert(intentStart>=0&&intentEnd>intentStart,'locate production input FX intent lifecycle');
 assert(orderEnd>intentEnd,'locate production input FX chain choice handling');
 assert(pollStart>=0&&pollEnd>pollStart,'locate production snapshot poll');
 const sendBody=source.slice(sendStart,sendEnd);
 const intentBody=source.slice(intentStart,intentEnd);
 const orderBody=source.slice(intentStart,orderEnd);
 const pollBody=source.slice(pollStart,pollEnd);
 const inputFxCatalogStub=[
  {key:'eq',backend:'native:eq',letter:'Q',name:'EQ (10-Band)'},
  {key:'compressor',backend:'native:compressor',letter:'C',name:'COMPRESSOR'},
  {key:'delay',backend:'native:delay',letter:'D',name:'DELAY'},
  {key:'drive',backend:'native:drive',letter:'T',name:'DISTORTION'},
  {key:'fuzz',backend:'native:fuzz',letter:'F',name:'FUZZ'},
  {key:'reverb',backend:'native:reverb',letter:'B',name:'CONV. REVERB'},
  {key:'dusk',backend:'native:dusk',letter:'K',name:'DUSK'},
  {key:'zigZ',backend:'native:zigZ',letter:'Z',name:'ZigZ'}];
 {
  let snapshot={generation:7},calls=[],errors=[],refreshes=0;
  let rpcHandler=async request=>{calls.push(request);return {ok:true};};
  const sendContext={get snapshot(){return snapshot;},rpc:request=>rpcHandler(request),notify:message=>errors.push(message),refresh:()=>{++refreshes;},showInputFxPresetSelection:()=>{},inputFxPresetSelection:'',document:{},window:{AionEffectCatalog:inputFxCatalogStub}};
  vm.createContext(sendContext);
  vm.runInContext(fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8'),sendContext);
  sendContext.window.AionEffectCatalog=inputFxCatalogStub;
  const sendMixer=vm.runInContext(sendBody+'\n'+intentBody+'\nsendMixer',sendContext);
  await sendMixer({trim:0.5});
  assert.deepEqual(JSON.parse(JSON.stringify(calls[0])),{operation:'mixer',action:'set',inputId:0,generation:7,trim:0.5});
  await sendMixer({monitorLevel:0.25},true);
  assert.deepEqual(JSON.parse(JSON.stringify(calls[1])),{operation:'mixer',action:'monitor',generation:7,monitorLevel:0.25});
  await sendMixer({loopCaptureTap:'dry'});
  assert.deepEqual(JSON.parse(JSON.stringify(calls[2])),{operation:'mixer',action:'set',inputId:0,generation:7,loopCaptureTap:'dry'});
  assert.deepEqual(errors,[],'successful mixer sends emit no spurious notify errors');
  rpcHandler=async()=>({ok:false,error:'Input mixer command rejected'});
  await sendMixer({fader:1.5});
  assert.equal(errors.at(-1),'Input mixer command rejected','native mixer rejection surfaces');
  rpcHandler=async()=>{throw Error('transport');};
  await sendMixer({pan:3});
  assert.equal(errors.at(-1),'transport','mixer transport failure surfaces');
  assert.equal(refreshes,5,'every attempted mixer send refreshes telemetry');
  rpcHandler=async request=>{calls.push(request);return {ok:true};};
  snapshot={generation:11};
  await sendMixer({slot:2,backend:'native:eq',expectedBackend:'native:eq',enabled:true},false,'fx');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'fx',inputId:0,generation:11,slot:2,backend:'native:eq',expectedBackend:'native:eq',enabled:true},
   'input placement enable sends generation and expectedBackend guard');
  snapshot={generation:12};
  await sendMixer({slot:1,backend:'native:eq',expectedBackend:'native:eq',parameters:{p1Gain:7.5}},false,'fx');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'fx',inputId:0,generation:12,slot:1,backend:'native:eq',expectedBackend:'native:eq',parameters:{p1Gain:7.5}},
   'input parameter edit sends exact changed-field request');
  snapshot={generation:13};
  await sendMixer({slot:1,backend:'native:eq',expectedBackend:'native:eq',reset:true},false,'fx');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'fx',inputId:0,generation:13,slot:1,backend:'native:eq',expectedBackend:'native:eq',reset:true},
   'input reset sends native reset field');
  await sendMixer({order:'QCDT'},false,'chain');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'chain',inputId:0,generation:13,order:'QCDT'},
   'chain order sends chain-only request');
  await sendMixer({presetId:4},false,'applyChainPreset');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {operation:'mixer',action:'applyChainPreset',inputId:0,generation:13,presetId:4},
   'chain preset recall sends order-only request');
  assert.equal(errors.length,2,'successful input FX, chain and preset sends emit no spurious notify errors');
  snapshot=null;const beforeNull=calls.length;await sendMixer({mute:true});
  assert.equal(calls.length,beforeNull,'no snapshot sends no mixer request');
  console.log('PASS: native INPUT strip controls bridge exact generation-bound request shapes, expectedBackend placement guards, chain/full presets and monitor isolation');
 }
 {
  const makeHarness=async()=>{
   const state={snapshot:null,calls:[],errors:[],refreshes:0,snapshotQueue:[],tabClicks:0,scrolls:[]};
   let handler=async()=>({ok:true});
   const makeEl=(id='')=>{
    const listeners={};
    const el={id,listeners,className:'',textContent:'',disabled:false,value:'',dataset:{},style:{},children:[],attrs:{},
     append(...nodes){this.children.push(...nodes);},replaceChildren(...nodes){this.children=nodes;},
     addEventListener(type,fn){(listeners[type]??=[]).push(fn);},
     setAttribute(name,value){this.attrs[name]=String(value);},
     getAttribute(name){return this.attrs[name]??null;},querySelectorAll:()=>[],querySelector:()=>null,
     scrollIntoView(options){state.scrolls.push({element:el,options});},
     click(){for(const fn of listeners.click||[])fn({type:'click',target:el,preventDefault(){},stopPropagation(){}});}};
    return el;
   };
   const scopeActiveCount=makeEl('native-input-fx-scope-active-count');
   // The bespoke strip active-count control was removed from the regular toolbar;
   // its diagnostic/behavioral coverage now targets the scope-panel summary only.
   const activeCount=scopeActiveCount;
   const scopePanel=makeEl('native-input-fx-panel');
   const sticky=makeEl();sticky.getBoundingClientRect=()=>({height:40});
   const tab=makeEl('native-fx-tab-input-0');tab.click=()=>{++state.tabClicks;};
   let api=null;
   const context={
    get snapshot(){return state.snapshot;},
    set snapshot(value){state.snapshot=value;},
    rpc:request=>{
     if(request.operation==='snapshot'){
      const next=state.snapshotQueue.shift();
      if(next===undefined)return Promise.reject(Error('No snapshot reply queued'));
      return Promise.resolve(next).then(reply=>({ok:true,tracks:[],...(reply||{})}));
     }
     state.calls.push(request);return handler(request);
    },
    notify:message=>state.errors.push(message),
    refresh:()=>{++state.refreshes;api.syncInputFxStrip(true);api.renderInputFxPanels(true);},
    showInputFxPresetSelection:()=>{},
    inputFxPresetSelection:'',
    inputFxScopeActiveCount:scopeActiveCount,
    inputFxPanel:scopePanel,
    inputFxChain:makeEl(),
    inputFxChainPreset:makeEl(),
    inputFxScopeChainPreset:makeEl(),
    inputFxOpen:makeEl(),
    inputFxLinks:makeEl(),
    inputFxMixinLink:makeEl(),
    fxMixTimeSel:null,
    inputFxLayoutGeneration:null,inputFxChainSerial:0,inputFxRejectedChain:false,
    document:{activeElement:null,createElement:()=>makeEl(),
     querySelector:selector=>selector==='.sticky-top'?sticky:null,
     getElementById:id=>id==='native-fx-tab-input-0'?tab:null},
    window:{AionEffectCatalog:inputFxCatalogStub,AionCreateEffectPanel:()=>({update(){},destroy(){}}),
     AionEqPresetValues:name=>['Drums','Bass','Guitar','Vocal Presence','Telephone'].includes(name)?{lcFreq:30,lsFreq:80,lsGain:3,p1Freq:400,p1Gain:-4,p1Q:1,hsFreq:8000,hsGain:3,hcFreq:18000}:null},
    inputFxPanels:makeEl(),inputFxActive:true,documentPane:null,rows:[{}],alive:true,enabled:()=>true,
    scheduler:{reset(){},cancel(){},pump(){}},stutter:{cancel(){}},keyboard:{cancel(){}},
    midi:{render(){}},mergeNotice:{observe(){}},
    releaseStutter:()=>{},createRows:()=>{},createLiveRows:()=>{},
    lastFrame:0,advancedAt:Date.now(),pending:null,pollTimer:0,
    setTimeout:()=>1,clearTimeout:()=>{}
   };
   vm.createContext(context);
   const customEqPresetValues=context.window.AionEqPresetValues;
   vm.runInContext(fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8'),context);
   context.window.AionEffectCatalog=inputFxCatalogStub;
   context.window.AionCreateEffectPanel=()=>({update(){},destroy(){}});
   if(customEqPresetValues)context.window.AionEqPresetValues=customEqPresetValues;
   vm.runInContext(sendBody+'\n'+orderBody+'\n'+pollBody+`
    this.__fx={
     sendMixer,createTarget:createInputFxTarget,setEnabled:setInputFxEnabled,addPlacement:inputFxAddPlacement,
     effectiveEnabled:inputFxEffectiveEnabled,intents:inputFxEnabledIntents,
     mutationSerial:()=>inputFxMutationSerial,
     renderInputFxPanels,syncInputFxStrip,poll,entries:()=>inputFxPanelsBySlot,panels:()=>inputFxPanels,
     openInputFxTarget,openInputFxSummary,bindInputFxSummaryControls,
     applyInputFxOrder,rejected:()=>inputFxRejectedChain,serial:()=>inputFxChainSerial,
     chainPresetControls:()=>({strip:inputFxChainPreset,scope:inputFxScopeChainPreset}),
     chainInput:()=>inputFxChain,
     links:()=>inputFxLinks,
     setActiveElement:element=>{document.activeElement=element;},
     activeElement:()=>document.activeElement
    };`,context);
   api=context.__fx;
   api.setRpc=fn=>{handler=fn;};
   api.queueSnapshot=value=>{state.snapshotQueue.push(value);};
   api.setSnapshot=async value=>{api.queueSnapshot(value);await api.poll();};
   api.bindInputFxSummaryControls([scopeActiveCount]);
   const h={state,api,activeCount,scopeActiveCount,scopePanel,setRpc:api.setRpc,setSnapshot:api.setSnapshot,
    eqTarget:()=>api.createTarget({key:'eq',backend:'native:eq'},0)};
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:false},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   return h;
  };
  const seedTwo=async harness=>{
   await harness.api.setEnabled(0,'native:eq',true);
   await harness.api.setEnabled(1,'native:delay',true);
   assert.deepEqual([...harness.api.intents.keys()].sort(),['0:native:eq','1:native:delay'],'seed two input FX enabled intents');
  };
  // Rapid double toggle from both native enabled states keeps the immediate
  // checkbox intent while still dispatching both guarded requests.
  for(const baseline of [false,true]){
   const h=await makeHarness();
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:baseline},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   const resolvers=[];
   h.setRpc(()=>new Promise(resolve=>resolvers.push(resolve)));
   const target=h.eqTarget();
   const first=target.dispatch('toggle');
   const second=target.dispatch('toggle');
   assert.equal(h.state.calls.length,2,'rapid double toggle from '+baseline+' sends both requests');
   assert.equal(h.state.calls[0].enabled,!baseline,'first rapid toggle targets opposite enabled state');
   assert.equal(h.state.calls[1].enabled,baseline,'second rapid toggle reverses the first intent');
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls[0])),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:0,backend:'native:eq',expectedBackend:'native:eq',enabled:!baseline},
    'rapid toggle keeps exact generation and expectedBackend guard');
   assert.equal(h.api.effectiveEnabled(0,'native:eq',baseline),baseline,'rapid double toggle keeps immediate intent');
   resolvers[0]({ok:true});resolvers[1]({ok:true});
   const replies=await Promise.all([first,second]);
   assert.deepEqual(replies.map(reply=>reply?.ok),[true,true],'both rapid toggle replies resolve');
   assert.deepEqual(h.state.errors,[],'successful rapid double toggle emits no notify errors');
   const intent=h.api.intents.get('0:native:eq');
   assert(intent&&intent.settled&&intent.value===baseline,'final rapid toggle intent settles to the starting state');
   assert.equal(h.activeCount.textContent,`${baseline?1:0}/2 ACTIVE`,'active-count summary follows the rapid toggle intent state');
   assert.equal(h.scopeActiveCount.textContent,h.activeCount.textContent,'scope-panel summary matches the strip summary after rapid toggle');
   assert.equal(h.scopeActiveCount.dataset.enabled,h.activeCount.dataset.enabled,'scope-panel summary matches the strip active-state colour flag');
   assert.equal(h.activeCount.title,`Input 0 FX chain: ${baseline?1:0} of 2 placements active`,'active-count title follows the rapid toggle intent state');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope-panel title matches the strip title after rapid toggle');
  }
  {
   const h=await makeHarness();
   assert.equal(h.activeCount.textContent,'0/2 ACTIVE','active-count summary reflects native disabled placements');
   assert.equal(h.scopeActiveCount.textContent,'0/2 ACTIVE','scope-panel summary reflects native disabled placements');
   assert.equal(h.scopeActiveCount.dataset.enabled,'false','scope-panel summary shows the inactive colour state');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 0 of 2 placements active','inactive strip title reflects zero active placements');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'inactive scope title matches the strip title');
   let deliverSnapshot=null;
   const staleSnapshot=new Promise(resolve=>{deliverSnapshot=resolve;});
   h.api.queueSnapshot(staleSnapshot);
   const polling=h.api.poll();
   await h.eqTarget().dispatch('toggle');
   const entry=h.api.entries().get(0);
   assert(entry&&entry.wrapper.children[0].children.includes(entry.status),'placement header owns the state indicator');
   assert.equal(entry.status.textContent,'ACTIVE','production renderInputFxPanels shows active state after effective toggle');
   assert.equal(entry.status.dataset.enabled,'true');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','active-count summary reflects effective toggle intent');
   assert.equal(h.activeCount.dataset.enabled,'true');
   assert.equal(h.scopeActiveCount.textContent,'1/2 ACTIVE','scope-panel summary reflects effective toggle intent');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true','scope-panel summary shows the active colour state');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active','strip title reflects effective toggle intent');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope title matches the strip title after effective toggle');
   const fence=h.api.mutationSerial();
   deliverSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:false},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   await polling;
   assert(fence>0,'toggle advanced the input FX mutation serial');
   assert.equal(h.api.effectiveEnabled(0,'native:eq',false),true,'settled intent overrides a stale pre-fence snapshot');
   assert.equal(h.api.effectiveEnabled(0,'native:eq',false),true,'repeated pre-fence snapshots retain the settled intent');
   assert(h.api.intents.has('0:native:eq'),'stale pre-fence snapshot does not delete the settled intent');
   assert.equal(entry.status.textContent,'ACTIVE','pre-fence snapshot keeps the active header state');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','pre-fence snapshot retains the effective active-count summary');
   assert.equal(h.scopeActiveCount.textContent,'1/2 ACTIVE','pre-fence snapshot retains the effective scope-panel summary');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active','pre-fence snapshot retains the strip title');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'pre-fence snapshot retains the scope title');
   assert.deepEqual(h.state.errors,[]);
  }
  {
   const h=await makeHarness();
   await h.eqTarget().dispatch('toggle');
   const entry=h.api.entries().get(0);
   assert.equal(entry.status.textContent,'ACTIVE','production renderInputFxPanels shows active state after effective toggle');
   assert.equal(entry.status.dataset.enabled,'true');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','active-count summary reflects the effective toggle intent');
   assert.equal(h.scopeActiveCount.textContent,'1/2 ACTIVE','scope-panel summary reflects the effective toggle intent');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true');
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:false},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   assert.equal(h.api.effectiveEnabled(0,'native:eq',false),false,'post-fence snapshot expires settled intent to native state');
   assert(!h.api.intents.has('0:native:eq'),'post-fence expiry removes the settled intent');
   assert.equal(entry.status.textContent,'BYPASSED','post-fence expiry returns the placement header to bypassed');
   assert.equal(entry.status.dataset.enabled,'false');
   assert.equal(h.activeCount.textContent,'0/2 ACTIVE','post-fence expiry returns the active-count summary to native state');
   assert.equal(h.activeCount.dataset.enabled,'false');
   assert.equal(h.scopeActiveCount.textContent,'0/2 ACTIVE','post-fence expiry returns the scope-panel summary to native state');
   assert.equal(h.scopeActiveCount.dataset.enabled,'false');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 0 of 2 placements active','post-fence expiry returns the strip title to native state');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'post-fence expiry keeps the scope title synchronized');
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:true},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   assert.equal(h.api.effectiveEnabled(0,'native:eq',true),true,'expired intent no longer overrides later native state');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','active-count summary reflects later native enabled state');
   assert.equal(h.scopeActiveCount.textContent,'1/2 ACTIVE','scope-panel summary reflects later native enabled state');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active','strip title reflects later native enabled state');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope title reflects later native enabled state');
   assert.deepEqual(h.state.errors,[]);
  }
  {
   const h=await makeHarness();
   await seedTwo(h);
   assert.equal(h.activeCount.textContent,'2/2 ACTIVE','active-count summary reflects both seeded placement intents');
   assert.equal(h.scopeActiveCount.textContent,'2/2 ACTIVE','scope-panel summary reflects both seeded placement intents');
   const reply=await h.api.sendMixer({slot:0,backend:'native:eq',expectedBackend:'native:eq',parameters:{p1Gain:3}},false,'fx');
   assert.equal(reply.ok,true);
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:0,backend:'native:eq',expectedBackend:'native:eq',parameters:{p1Gain:3}});
   assert.deepEqual([...h.api.intents.keys()],['1:native:delay'],'accepted non-toggle input FX mutation clears only affected slot intents');
   assert.equal(h.api.effectiveEnabled(0,'native:eq',false),false,'cleared slot falls back to native disabled state');
   assert.equal(h.api.effectiveEnabled(1,'native:delay',false),true,'other-slot input FX intent remains');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','active-count summary drops the cleared slot intent');
   assert.equal(h.scopeActiveCount.textContent,'1/2 ACTIVE','scope-panel summary drops the cleared slot intent');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active','strip title drops the cleared slot intent');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope title drops the cleared slot intent');
   assert.deepEqual(h.state.errors,[]);
  }
  {
   const h=await makeHarness();
   await seedTwo(h);
   h.setRpc(async()=>({ok:false,error:'rejected'}));
   const reply=await h.api.sendMixer({slot:0,backend:'native:eq',expectedBackend:'native:eq',reset:true},false,'fx');
   assert.equal(reply.ok,false);
   assert.equal(h.api.intents.size,2,'rejected non-toggle input FX mutation retains slot intents');
   assert.equal(h.scopeActiveCount.textContent,'2/2 ACTIVE','rejected non-toggle input FX mutation retains the scope-panel summary');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 2 of 2 placements active','rejected non-toggle mutation retains the strip title');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'rejected non-toggle mutation retains the scope title');
   assert.deepEqual(h.state.errors,['rejected']);
  }
  for(const [action,fields] of [
   ['chain',{order:'QCDT'}],
   ['applyChainPreset',{presetId:4}],
   ['applyPreset',{presetId:5}]
  ]){
   const h=await makeHarness();
   await seedTwo(h);
   const reply=await h.api.sendMixer(fields,false,action);
   assert.equal(reply.ok,true,'accepted '+action+' input mutation succeeds');
   assert.equal(h.api.intents.size,0,'accepted '+action+' clears all input FX enabled intents');
   assert.equal(h.activeCount.textContent,'0/2 ACTIVE','accepted '+action+' resets the active-count summary');
   assert.equal(h.scopeActiveCount.textContent,'0/2 ACTIVE','accepted '+action+' resets the scope-panel summary');
   assert.equal(h.scopeActiveCount.dataset.enabled,'false');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 0 of 2 placements active','accepted '+action+' resets the strip title');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'accepted '+action+' resets the scope title');
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action,inputId:0,generation:7,...fields},'accepted '+action+' sends exact request');
   assert.deepEqual(h.state.errors,[]);
  }
  {
   const h=await makeHarness();
   const entry=h.api.entries().get(0);
   assert.equal(entry.status.textContent,'BYPASSED','initial disabled placement header shows bypassed');
   assert.equal(h.activeCount.textContent,'0/2 ACTIVE','initial active-count summary reflects native disabled placements');
   assert.equal(h.scopeActiveCount.textContent,'0/2 ACTIVE','initial scope-panel summary reflects native disabled placements');
   assert.equal(h.scopeActiveCount.dataset.enabled,'false');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 0 of 2 placements active','initial strip title reflects native disabled placements');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'initial scope title reflects native disabled placements');
   assert.equal(h.activeCount.getAttribute('aria-label'),'Input 0 FX chain: 0 of 2 placements active','initial strip aria-label reflects zero active placements');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.getAttribute('aria-label'),'initial scope aria-label reflects zero active placements');
   assert.equal(entry.status.getAttribute('aria-label'),'Input 0 FX placement 1 BYPASSED','initial bypassed placement aria-label carries no preset text');
   h.setRpc(async()=>({ok:false,error:'Input mixer command rejected'}));
   const reply=await h.eqTarget().dispatch('toggle');
   assert.deepEqual(JSON.parse(JSON.stringify(reply)),{ok:false,error:'Input mixer command rejected'});
   assert.equal(h.api.intents.size,0,'rejected toggle rolls back its intent');
   assert.equal(h.api.effectiveEnabled(0,'native:eq',false),false,'rejected toggle falls back to native disabled state');
   assert.equal(entry.status.textContent,'BYPASSED','rejected toggle rolls the placement header back to bypassed');
   assert.equal(entry.status.dataset.enabled,'false');
   assert.equal(h.activeCount.textContent,'0/2 ACTIVE','rejected toggle rolls the active-count summary back to native state');
   assert.equal(h.scopeActiveCount.textContent,'0/2 ACTIVE','rejected toggle rolls the scope-panel summary back to native state');
   assert.equal(h.scopeActiveCount.dataset.enabled,'false');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 0 of 2 placements active','rejected toggle rolls the strip title back to native state');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'rejected toggle rolls the scope title back to native state');
   assert.equal(h.activeCount.getAttribute('aria-label'),'Input 0 FX chain: 0 of 2 placements active','rejected toggle rolls summary aria-labels back to native state');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.getAttribute('aria-label'),'rejected toggle keeps both summary aria-labels synchronized');
   assert.deepEqual(h.state.errors,['Input mixer command rejected'],'rejected toggle surfaces once without spurious errors');
  }
  {
   const h=await makeHarness();
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[{slot:0,backend:'native:eq',enabled:true}]}]}});
   assert.equal(h.activeCount.textContent,'1/1 ACTIVE','active-count summary reflects native enabled placement');
   assert.equal(h.scopeActiveCount.textContent,'1/1 ACTIVE','scope-panel summary reflects native enabled placement');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 1 placements active','strip title reflects native enabled placement');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope title reflects native enabled placement');
   assert.equal(h.activeCount.getAttribute('aria-label'),'Input 0 FX chain: 1 of 1 placements active','strip aria-label reflects native enabled placement');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.getAttribute('aria-label'),'scope aria-label reflects native enabled placement');
   h.setRpc(async()=>{throw Error('transport');});
   const reply=await h.eqTarget().dispatch('toggle');
   assert.equal(reply,null,'transport-failed toggle returns no reply');
   assert.equal(h.api.intents.size,0,'transport-failed toggle rolls back its intent');
   assert.equal(h.api.effectiveEnabled(0,'native:eq',true),true,'transport-failed toggle rolls back to native enabled state');
   assert.equal(h.activeCount.textContent,'1/1 ACTIVE','transport-failed toggle rolls the active-count summary back to native enabled state');
   assert.equal(h.scopeActiveCount.textContent,'1/1 ACTIVE','transport-failed toggle rolls the scope-panel summary back to native enabled state');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 1 placements active','transport-failed toggle rolls the strip title back to native enabled state');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'transport-failed toggle rolls the scope title back to native enabled state');
   assert.deepEqual(h.state.errors,['transport'],'transport-failed toggle surfaces once');
  }
  {
   // Placement headers/status and the active-placement summary tooltip surface
   // each active placement's natively stored preset name. Duplicate placements
   // stay independent and preset changes update in place without rebuilding panels.
   const snapshot=(slots,generation=7)=>({generation,mixer:{inputs:[{fxSlots:slots}]}});
   const h=await makeHarness();
   await h.setSnapshot(snapshot([
    {slot:0,backend:'native:eq',enabled:true,preset:'Drums'},
    {slot:1,backend:'native:eq',enabled:true,preset:'Bass'},
    {slot:2,backend:'native:compressor',enabled:false,preset:'drums'}]));
   const entries=h.api.entries();
   assert.equal(entries.get(0).wrapper.getAttribute('aria-label'),'Input 0 FX placement 1 EQ (10-Band) (Q)','placement section accessible name matches its visible header effect and letter');
   assert.equal(entries.get(1).wrapper.getAttribute('aria-label'),'Input 0 FX placement 2 EQ (10-Band) (Q)','duplicate placement section keeps its own slot in the accessible name');
   assert.equal(entries.get(2).wrapper.getAttribute('aria-label'),'Input 0 FX placement 3 COMPRESSOR (C)','bypassed placement section is named from its own header effect and letter');
   for(const entry of entries.values()){
    assert.equal(entry.status.getAttribute('role'),'status',entry.status.id+' status span is a live status region');
    assert.equal(entry.status.getAttribute('aria-live'),'polite',entry.status.id+' status span announces non-intrusively');
   }
   assert.equal(entries.get(0).status.textContent,'ACTIVE · Drums','active EQ placement header shows its stored preset');
   assert.equal(entries.get(1).status.textContent,'ACTIVE · Bass','duplicate EQ placement keeps its own stored preset in its header');
   assert.equal(entries.get(2).status.textContent,'BYPASSED · drums','bypassed placement header still reports its natively stored preset');
   assert(entries.get(0).status.title.includes('Drums')&&entries.get(1).status.title.includes('Bass'),'placement status tooltip names the stored preset');
   assert.equal(entries.get(0).status.getAttribute('aria-label'),'Input 0 FX placement 1 ACTIVE · Drums','active placement status aria-label carries state and stored preset');
   assert.equal(entries.get(1).status.getAttribute('aria-label'),'Input 0 FX placement 2 ACTIVE · Bass','duplicate active placement status aria-label stays independent');
   assert.equal(entries.get(2).status.getAttribute('aria-label'),'Input 0 FX placement 3 BYPASSED · drums','bypassed placement status aria-label carries state and stored preset');
   assert(entries.get(0).wrapper.children[0].children.includes(entries.get(0).status),'placement header owns the preset-bearing status');
   const expectedTitle='Input 0 FX chain: 2 of 3 placements active · FX 1 Q: Drums; FX 2 Q: Bass';
   assert.equal(h.activeCount.title,expectedTitle,'strip summary tooltip lists each active placement preset with its slot/letter');
   assert.equal(h.scopeActiveCount.title,expectedTitle,'scope-panel summary tooltip shares the active preset list');
   assert.equal(h.activeCount.getAttribute('aria-label'),expectedTitle,'strip summary aria-label carries the active count and preset list');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),expectedTitle,'scope summary aria-label carries the active count and preset list');
   assert.equal(h.activeCount.title,expectedTitle,'duplicate placements remain independently listed');
   assert(!h.activeCount.title.includes('FX 3')&&!h.activeCount.title.includes('bypassed'),'bypassed placement preset is not listed in the active summary');
   const slot1=h.api.createTarget({key:'eq',backend:'native:eq'},1);
   const slot1Entry=entries.get(1);
   const presetReply=await slot1.dispatch('preset',{preset:'Guitar'});
   assert.equal(presetReply.ok,true,'input EQ preset apply succeeds');
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:1,backend:'native:eq',expectedBackend:'native:eq',preset:'Guitar'},
    'preset apply targets the duplicate placement slot');
   await h.setSnapshot(snapshot([
    {slot:0,backend:'native:eq',enabled:true,preset:'Drums'},
    {slot:1,backend:'native:eq',enabled:true,preset:'Guitar'},
    {slot:2,backend:'native:compressor',enabled:false,preset:'drums'}]));
   assert.equal(h.api.entries().get(1),slot1Entry,'preset apply refreshes the existing placement without rebuilding its focused selector');
   assert.equal(h.api.entries().get(0).status.textContent,'ACTIVE · Drums','preset apply leaves the other duplicate placement header unchanged');
   assert.equal(h.api.entries().get(1).status.textContent,'ACTIVE · Guitar','preset apply updates only the target placement header');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 2 of 3 placements active · FX 1 Q: Drums; FX 2 Q: Guitar','strip tooltip updates after preset apply');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope tooltip updates after preset apply');
   assert.equal(h.api.entries().get(1).status.getAttribute('aria-label'),'Input 0 FX placement 2 ACTIVE · Guitar','preset apply updates the target placement aria-label in place');
   assert.equal(h.activeCount.getAttribute('aria-label'),h.activeCount.title,'strip summary aria-label updates after preset apply');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.title,'scope summary aria-label updates after preset apply');
   // Manual/MIDI parameter edit clears the stored preset on one placement only.
   const edited=await h.eqTarget().dispatch('set',{values:{p1Gain:5}});
   assert.equal(edited.ok,true,'manual/MIDI input parameter edit succeeds');
   await h.setSnapshot(snapshot([
    {slot:0,backend:'native:eq',enabled:true,preset:'',parameters:{p1Gain:5}},
    {slot:1,backend:'native:eq',enabled:true,preset:'Guitar'},
    {slot:2,backend:'native:compressor',enabled:false,preset:'drums'}]));
   assert.equal(h.api.entries().get(0).status.textContent,'ACTIVE','manual edit clearing removes the stored preset from the header');
   assert.equal(h.api.entries().get(1).status.textContent,'ACTIVE · Guitar','manual edit cannot clear the duplicate placement preset header');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 2 of 3 placements active · FX 2 Q: Guitar','manual/MIDI edit clears only its placement preset from the tooltip');
   assert.equal(h.scopeActiveCount.title,h.activeCount.title,'scope tooltip follows manual/MIDI edit clearing');
   assert.equal(h.api.entries().get(0).status.getAttribute('aria-label'),'Input 0 FX placement 1 ACTIVE','manual edit clearing removes the stored preset from the empty-preset placement aria-label');
   assert.equal(h.api.entries().get(1).status.getAttribute('aria-label'),'Input 0 FX placement 2 ACTIVE · Guitar','manual edit keeps the duplicate placement aria-label');
   assert.equal(h.activeCount.getAttribute('aria-label'),'Input 0 FX chain: 2 of 3 placements active · FX 2 Q: Guitar','strip summary aria-label drops the cleared preset');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.getAttribute('aria-label'),'scope summary aria-label follows manual/MIDI edit clearing');
   // Rejected preset request retains the authoritative stored name and error behavior.
   h.setRpc(async()=>({ok:false,error:'Input mixer command rejected'}));
   const rejected=await h.eqTarget().dispatch('preset',{preset:'Drums'});
   assert.equal(rejected.ok,false,'rejected preset request fails');
   assert.equal(h.api.entries().get(0).status.textContent,'ACTIVE','rejected preset request leaves the header at native state');
   assert.equal(h.api.entries().get(1).status.textContent,'ACTIVE · Guitar','rejected preset request leaves duplicate placement header at native state');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 2 of 3 placements active · FX 2 Q: Guitar','rejected preset request leaves tooltip at native state');
   assert.equal(h.api.entries().get(0).status.getAttribute('aria-label'),'Input 0 FX placement 1 ACTIVE','rejected preset request leaves the placement aria-label at native state');
   assert.equal(h.activeCount.getAttribute('aria-label'),'Input 0 FX chain: 2 of 3 placements active · FX 2 Q: Guitar','rejected preset request leaves summary aria-labels at native state');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.getAttribute('aria-label'),'rejected preset request keeps both summary aria-labels synchronized');
   assert.equal(h.state.errors.at(-1),'Input mixer command rejected','rejected preset request surfaces the native error');
   h.setRpc(async()=>({ok:true}));
   // Full preset recall replaces the chain and all stored preset names.
   const applied=await h.api.sendMixer({presetId:9},false,'applyPreset');
   assert.equal(applied.ok,true,'full preset recall succeeds');
   await h.setSnapshot(snapshot([
    {slot:0,backend:'native:eq',enabled:false,preset:'Vocal Presence'},
    {slot:1,backend:'native:compressor',enabled:true,preset:'drums'}]));
   assert.equal(h.api.entries().get(0).status.textContent,'BYPASSED · Vocal Presence','full preset recall updates placement header with stored preset');
   assert.equal(h.api.entries().get(1).status.textContent,'ACTIVE · drums','full preset recall updates each recalled placement header');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active · FX 2 C: drums','full preset recall updates the tooltip to active recalled presets');
   assert.equal(h.api.entries().get(0).status.getAttribute('aria-label'),'Input 0 FX placement 1 BYPASSED · Vocal Presence','full preset recall updates the bypassed placement aria-label');
   assert.equal(h.api.entries().get(1).status.getAttribute('aria-label'),'Input 0 FX placement 2 ACTIVE · drums','full preset recall updates the active placement aria-label');
   assert.equal(h.activeCount.getAttribute('aria-label'),h.activeCount.title,'full preset recall updates the strip summary aria-label');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.title,'full preset recall updates the scope summary aria-label');
   // Chain preset recall keeps stored settings/preset names while order changes.
   const chainRecall=await h.api.sendMixer({presetId:9},false,'applyChainPreset');
   assert.equal(chainRecall.ok,true,'chain preset recall succeeds');
   await h.setSnapshot(snapshot([
    {slot:0,backend:'native:compressor',enabled:true,preset:'drums'},
    {slot:1,backend:'native:eq',enabled:false,preset:'Vocal Presence'}]));
   assert.equal(h.api.entries().get(0).status.textContent,'ACTIVE · drums','chain recall header follows recalled order and stored preset');
   assert.equal(h.api.entries().get(1).status.textContent,'BYPASSED · Vocal Presence','chain recall keeps matching stored preset in its new slot header');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active · FX 1 C: drums','chain recall tooltip follows recalled order and stored preset names');
   assert.equal(h.api.entries().get(0).status.getAttribute('aria-label'),'Input 0 FX placement 1 ACTIVE · drums','chain recall updates placement aria-label with the new slot and preset');
   assert.equal(h.api.entries().get(1).status.getAttribute('aria-label'),'Input 0 FX placement 2 BYPASSED · Vocal Presence','chain recall keeps the matched preset in the moved placement aria-label');
   assert.equal(h.activeCount.getAttribute('aria-label'),h.activeCount.title,'chain recall updates the summary aria-label with slot/letter details');
   assert.equal(h.scopeActiveCount.getAttribute('aria-label'),h.activeCount.title,'chain recall keeps both summary aria-labels synchronized');
   // Fresh editor/reload builds the same visibility from native snapshot alone.
   const reloaded=await makeHarness();
   await reloaded.setSnapshot(snapshot([
    {slot:0,backend:'native:eq',enabled:true,preset:'Drums'},
    {slot:1,backend:'native:eq',enabled:true,preset:'Bass'},
    {slot:2,backend:'native:compressor',enabled:false,preset:'drums'}]));
   assert.equal(reloaded.api.entries().get(0).status.textContent,'ACTIVE · Drums','reload restores stored preset header without local state');
   assert.equal(reloaded.api.entries().get(1).status.textContent,'ACTIVE · Bass','reload restores duplicate placement stored presets independently');
   assert.equal(reloaded.activeCount.title,expectedTitle,'reload restores the active preset tooltip from the native snapshot');
   assert.equal(reloaded.api.entries().get(0).status.getAttribute('aria-label'),'Input 0 FX placement 1 ACTIVE · Drums','reload restores the placement aria-label from the native snapshot');
   assert.equal(reloaded.api.entries().get(1).status.getAttribute('aria-label'),'Input 0 FX placement 2 ACTIVE · Bass','reload restores duplicate placement aria-labels independently');
   assert.equal(reloaded.activeCount.getAttribute('aria-label'),expectedTitle,'reload restores the strip summary aria-label from the native snapshot');
   assert.equal(reloaded.scopeActiveCount.getAttribute('aria-label'),expectedTitle,'reload restores the scope summary aria-label from the native snapshot');
   console.log('PASS: input FX placement headers/status, active summary tooltips and accessible names surface natively stored presets through apply, manual/MIDI clearing, rejection, full/chain recall and reload');
  }
  {
   // The placement status live region must not mutate or re-announce on
   // unchanged polls, while real ACTIVE/BYPASSED and stored-preset changes do.
   const h=await makeHarness();
   const entry=h.api.entries().get(0);
   let textWrites=0,labelWrites=0;
   let text=entry.status.textContent;
   Object.defineProperty(entry.status,'textContent',{configurable:true,get(){return text;},set(value){++textWrites;text=String(value);}});
   const setAttribute=entry.status.setAttribute;
   entry.status.setAttribute=function(name,value){if(name==='aria-label')++labelWrites;return setAttribute.call(entry.status,name,value);};
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:false},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   assert.equal(textWrites,0,'unchanged snapshot poll does not rewrite the live status text');
   assert.equal(labelWrites,0,'unchanged snapshot poll does not rewrite the live status aria-label');
   assert.equal(entry.status.getAttribute('role'),'status','placement status keeps its status role across polls');
   assert.equal(entry.status.getAttribute('aria-live'),'polite','placement status keeps polite live semantics across polls');
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:true,preset:'Drums'},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   assert.equal(textWrites,1,'state/preset change rewrites the live status text once');
   assert.equal(labelWrites,1,'state/preset change rewrites the live status aria-label once');
   assert.equal(entry.status.textContent,'ACTIVE · Drums','live status text exposes the stored preset state change');
   assert.equal(entry.status.getAttribute('aria-label'),'Input 0 FX placement 1 ACTIVE · Drums','live status accessible label exposes the stored preset state change');
   assert.equal(h.activeCount.getAttribute('aria-label'),'Input 0 FX chain: 1 of 2 placements active · FX 1 Q: Drums','summary accessible label still follows the same state');
   console.log('PASS: INPUT 0 FX placement sections carry accessible effect names and status spans are non-spamming polite live regions');
  }
  {
   // Nested controls inside shared input placement panels receive placement-
   // specific accessible names without touching shared loop-track markup,
   // visible labels, titles, IDs or focus/event behavior.
   const helperStart=source.indexOf('        function labelInputFxPlacementControls(');
   const helperEnd=source.indexOf('        function buildInputFxPanel(',helperStart);
   assert(helperStart>=0&&helperEnd>helperStart,'locate production input FX nested control labeling helper');
   assert(source.includes('labelInputFxPlacementControls(wrapper,meta,slot);'),'placement construction labels nested controls');
   assert(source.includes('labelInputFxPlacementControls(entry.wrapper,entry.meta,entry.slot);'),'panel refresh labels late-created nested controls');
   for(const file of ['equalizer.js','compressor.js','delay.js','drive.js','reverb.js','dusk.js'])
    assert(!fs.readFileSync(path.join(root,'resources/native',file),'utf8').includes('labelInputFxPlacementControls'),file+' keeps shared loop-track panel provisioning untouched');
   const helperScope={};
   vm.createContext(helperScope);
   vm.runInContext(source.slice(helperStart,helperEnd)+'\nthis.labelPlacement=labelInputFxPlacementControls;',helperScope);
   const makeControl=(tag,id,options={})=>{
    const attrs={};
    if(options.aria!==undefined)attrs['aria-label']=options.aria;
    const control={
     tagName:tag.toUpperCase(),id,textContent:options.text||'',title:options.title||'',className:options.className||'',
     checked:false,disabled:false,attrs,
     getAttribute(name){return attrs[name]??null;},
     setAttribute(name,value){attrs[name]=String(value);},
     closest(selector){return selector==='label'?options.parentLabel||null:null;}
    };
    return control;
   };
   const makePlacement=(slot,meta,controls,labelTexts={})=>{
    const labels=new Map(Object.entries(labelTexts).map(([id,text])=>[id,{textContent:text}]));
    const module={querySelectorAll:()=>controls,querySelector:selector=>{
     const match=/^label\[for="([^"]+)"\]$/.exec(selector);
     return match?labels.get(match[1])||null:null;
    }};
    return {slot,meta,controls,module,wrapper:{querySelector:selector=>selector==='.retro-module'?module:null}};
   };
   const buildEq=(slot)=>{
    const prefix=`native-input-0-fx-${slot}-`;
    const parentLabel={textContent:' Sync to Tempo'};
    const controls=[
     makeControl('input',prefix+'native-eq-enabled',{className:'enabled'}),
     makeControl('select',prefix+'sel_eq',{aria:'EQ Preset',title:'preset title'}),
     makeControl('button',prefix+'native-eq-reset',{text:'RESET',title:'reset tooltip'}),
     makeControl('select',prefix+'native-eq-band',{aria:'EQ point'}),
     makeControl('canvas',prefix+'eqCanvas',{aria:'EQ curve: click a point, drag frequency and gain'}),
     makeControl('input',prefix+'eqP1Gain'),
     makeControl('input',prefix+'native-eq-sync-check',{parentLabel})
    ];
    return makePlacement(slot,{key:'eq',name:'EQ',letter:'Q'},controls,{[prefix+'eqP1Gain']:'P1 G'});
   };
   const first=buildEq(0),second=buildEq(1);
   const firstTitles=first.controls.map(control=>control.title),firstText=first.controls.map(control=>control.textContent);
   const firstIds=first.controls.map(control=>control.id);
   helperScope.labelPlacement(first.wrapper,first.meta,0);
   helperScope.labelPlacement(second.wrapper,second.meta,1);
   const labelsOf=fixture=>Object.fromEntries(fixture.controls.map(control=>[control.id,control.getAttribute('aria-label')]));
   const firstLabels=labelsOf(first),secondLabels=labelsOf(second);
   const prefix0='Input 0 FX placement 1 ',prefix1='Input 0 FX placement 2 ';
   assert.equal(firstLabels[`native-input-0-fx-0-native-eq-enabled`],prefix0+'EQ enabled','shared effect enabled checkbox gets exact placement-specific accessible name');
   assert.equal(secondLabels[`native-input-0-fx-1-native-eq-enabled`],prefix1+'EQ enabled','duplicate placement enabled checkbox gets its own slot name');
   assert.equal(firstLabels[`native-input-0-fx-0-sel_eq`],prefix0+'EQ preset','shared effect preset selector gets exact placement-specific accessible name');
   assert.equal(secondLabels[`native-input-0-fx-1-sel_eq`],prefix1+'EQ preset','duplicate placement preset selector stays distinguishable');
   assert.equal(firstLabels[`native-input-0-fx-0-native-eq-reset`],prefix0+'EQ RESET','reset button keeps visible text with placement context');
   assert.equal(firstLabels[`native-input-0-fx-0-native-eq-band`],prefix0+'EQ point','existing descriptive aria-label is retained with placement context');
   assert.equal(firstLabels[`native-input-0-fx-0-eqCanvas`],prefix0+'EQ curve: click a point, drag frequency and gain','canvas keeps existing instructions with placement context');
   assert.equal(firstLabels[`native-input-0-fx-0-eqP1Gain`],prefix0+'EQ P1 G','labeled slider receives placement-specific name from its visible label');
   assert.equal(firstLabels[`native-input-0-fx-0-native-eq-sync-check`],prefix0+'EQ Sync to Tempo','checkbox in visible label receives placement context');
   assert.deepEqual(first.controls.map(control=>control.title),firstTitles,'title tooltips are unchanged');
   assert.deepEqual(first.controls.map(control=>control.textContent),firstText,'visible text is unchanged');
   assert.deepEqual(first.controls.map(control=>control.id),firstIds,'IDs are unchanged');
   assert.equal(first.controls[0].checked,false,'checked state is untouched');
   assert.equal(first.controls[0].disabled,false,'disabled state is untouched');
   // Repeated polling/re-render passes are idempotent and never rewrite labels.
   const beforeWrites=first.controls.map(control=>control.writes||0);
   let writes=0;
   for(const control of first.controls){
    const original=control.setAttribute;
    control.setAttribute=function(name,value){++writes;return original.call(control,name,value);};
   }
   helperScope.labelPlacement(first.wrapper,first.meta,0);
   assert.equal(writes,0,'repeated labeling pass writes no aria-labels');
   assert.deepEqual(first.controls.map(control=>control.writes||0),beforeWrites,'unchanged control labels stay untouched');
   // Reverb engine selection is not mistaken for the preset selector.
   const rvPrefix='native-input-0-fx-2-';
   const reverbControls=[
    makeControl('input',rvPrefix+'native-reverb-enabled'),
    makeControl('select',rvPrefix+'sel_reverb',{aria:'Reverb Preset'}),
    makeControl('select',rvPrefix+'sel_reverb_engine',{aria:'Reverb Engine'}),
    makeControl('input',rvPrefix+'reverbVolume',{aria:'Volume'}),
    makeControl('button',rvPrefix+'native-reverb-reset',{text:'Reset'})
   ];
   const reverb=makePlacement(2,{key:'reverb',name:'Reverb',letter:'B'},reverbControls);
   helperScope.labelPlacement(reverb.wrapper,reverb.meta,2);
   const rvLabels=labelsOf(reverb);
   assert.equal(rvLabels[rvPrefix+'sel_reverb'],'Input 0 FX placement 3 Reverb preset','Reverb preset selector keeps exact preset name pattern');
   assert.equal(rvLabels[rvPrefix+'sel_reverb_engine'],'Input 0 FX placement 3 Reverb Engine','Reverb engine select keeps descriptive name with placement context');
   assert.equal(rvLabels[rvPrefix+'reverbVolume'],'Input 0 FX placement 3 Reverb Volume','existing slider aria-label is retained with placement context');
   assert.equal(rvLabels[rvPrefix+'native-reverb-reset'],'Input 0 FX placement 3 Reverb Reset','Reverb reset keeps visible text with placement context');
   assert.equal(reverbControls[0].getAttribute('aria-label'),'Input 0 FX placement 3 Reverb enabled','Reverb enabled checkbox has placement-specific name');
   // The shared loop-track panels still carry their original markup.
   assert(source.includes('wrapper.setAttribute(\'aria-label\',`Input 0 FX placement ${slot+1} ${meta.name} (${meta.letter})`);'),'placement section accessible name remains unchanged');
   assert(source.includes('clear.setAttribute(\'aria-label\',`Clear input FX slot ${slot+1}`);'),'clear button accessible name remains unchanged');
   assert(source.includes('statusLabel=`Input 0 FX placement ${entry.slot+1} ${statusText}`;'),'status live-region accessible name remains unchanged');
   assert(source.includes("toggle.setAttribute('aria-label',placed?`Input ${meta.name} placement ${placed.slot+1} enabled`:`Add Input ${meta.name}`);"),'input strip bypass toggle keeps its placement-specific name for placed effects and an honest add name otherwise');
   console.log('PASS: nested INPUT 0 FX placement controls receive idempotent placement-specific accessible names for duplicate and cross-effect panels without altering visible labels, titles, IDs or shared loop-track provisioning');
  }
  {
   // Chain/preset rebuild focus restoration: capture the focused placement
   // control before detaching, restore the equivalent control for a surviving
   // placement/effect, otherwise fall back to the chain field or the placement
   // summary when the chain field is disabled.
   const focusStart=source.indexOf('        function inputFxControlKey(');
   const focusEnd=source.indexOf('        function renderInputFxPanels(',focusStart);
   assert(focusStart>=0&&focusEnd>focusStart,'locate production input FX focus restoration helpers');
   assert(source.includes('focusRestore=inputFxFocusDescriptor(document.activeElement);'),'panel rebuild captures placement focus before detaching controls');
   assert(source.includes('if(focusRestore)restoreInputFxFocus(focusRestore,focusPrevious,list);'),'panel rebuild restores focus after rebuilding controls');
   const focusScope={inputFxPanels:null,inputFxChain:null,inputFxScopeActiveCount:null,inputFxActiveCount:null,inputFxPanelsBySlot:new Map()};
   vm.createContext(focusScope);
   vm.runInContext(source.slice(focusStart,focusEnd)+`
    this.controlKey=inputFxControlKey;
    this.descriptor=inputFxFocusDescriptor;
    this.decision=inputFxFocusDecision;
    this.fallback=inputFxFocusFallback;
    this.restore=restoreInputFxFocus;`,focusScope);
   const placement={dataset:{inputSlot:'1',backend:'native:eq'}};
   focusScope.inputFxPanels={contains:node=>node===placement};
   const controlOf=(id,dataset={})=>({id,dataset,closest:selector=>selector==='.input-fx-placement'?placement:null});
   assert.deepEqual(JSON.parse(JSON.stringify(focusScope.descriptor(controlOf('native-input-0-fx-1-eqP1Gain')))),
    {slot:1,backend:'native:eq',control:'eqP1Gain'},'focused placement control maps to its slot/effect and control key');
   assert.deepEqual(JSON.parse(JSON.stringify(focusScope.descriptor(controlOf('',{inputFxClear:'1'})))),
    {slot:1,backend:'native:eq',control:'clear'},'focused clear-slot button maps to the clear control key');
   assert.equal(focusScope.descriptor({id:'native-input-0-fx-1-eqP1Gain',closest:()=>null}),null,'focus outside a placement is not restored');
   const previous=[{slot:0,backend:'native:eq'},{slot:1,backend:'native:eq'},{slot:2,backend:'native:delay'}];
   const exact=[{slot:0,backend:'native:eq'},{slot:1,backend:'native:delay'},{slot:2,backend:'native:eq'}];
   assert.deepEqual(JSON.parse(JSON.stringify(focusScope.decision({slot:2,backend:'native:eq',control:'eqP1Gain'},previous,exact))),
    {slot:2,backend:'native:eq',control:'eqP1Gain'},'surviving slot/effect restores the equivalent control');
   const reordered=[{slot:0,backend:'native:delay'},{slot:1,backend:'native:eq'},{slot:2,backend:'native:eq'}];
   assert.deepEqual(JSON.parse(JSON.stringify(focusScope.decision({slot:1,backend:'native:eq',control:'eqP1Gain'},previous,reordered))),
    {slot:1,backend:'native:eq',control:'eqP1Gain'},'duplicate effect keeps its exact surviving slot identity');
   const uniquePrevious=[{slot:0,backend:'native:eq'},{slot:1,backend:'native:delay'}];
   const moved=[{slot:0,backend:'native:delay'},{slot:1,backend:'native:eq'}];
   assert.deepEqual(JSON.parse(JSON.stringify(focusScope.decision({slot:0,backend:'native:eq',control:'eqP1Gain'},uniquePrevious,moved))),
    {slot:1,backend:'native:eq',control:'eqP1Gain'},'uniquely moved effect restores its equivalent control in the new slot');
   const ambiguous=[{slot:0,backend:'native:eq'}];
   assert.equal(focusScope.decision({slot:1,backend:'native:eq',control:'eqP1Gain'},previous,ambiguous),null,'ambiguous removed duplicate placement falls back instead of guessing');
   assert.equal(focusScope.decision({slot:2,backend:'native:delay',control:''},previous,exact),null,'unidentified placement control falls back');
   const chain={disabled:false,focused:0,focus(){++this.focused;}};
   const scope={disabled:false,focused:0,focus(){++this.focused;}};
   focusScope.inputFxChain=chain;focusScope.inputFxScopeActiveCount=scope;
   assert.equal(focusScope.fallback(),chain,'enabled chain field is the primary focus fallback');
   chain.disabled=true;
   assert.equal(focusScope.fallback(),scope,'disabled chain field falls back to the placement summary');
   scope.disabled=true;
   assert.equal(focusScope.fallback(),null,'no enabled fallback leaves focus unforced');
   assert.equal(focusScope.controlKey(controlOf('native-input-0-fx-1-eqP1Gain'),1),'eqP1Gain','prefix control keys ignore the placement slot');
   chain.disabled=false;scope.disabled=false;
   // Restore actually focuses the rebuilt equivalent control and never an old
   // detached node, with preventScroll preserving the rebuild viewport.
   const restored={disabled:false,focus(options){restored.focusOptions=options;}};
   focusScope.inputFxPanelsBySlot.set(1,{slot:1,backend:'native:eq',wrapper:{querySelector:selector=>
    selector==='[id="native-input-0-fx-1-eqP1Gain"]'?restored:null},clear:{disabled:false,focus(){}}});
   focusScope.restore({slot:0,backend:'native:eq',control:'eqP1Gain'},uniquePrevious,moved);
   assert.equal(restored.focusOptions?.preventScroll,true,'equivalent rebuilt control receives focus without scroll');
   chain.focused=0;scope.focused=0;
   focusScope.restore({slot:0,backend:'native:eq',control:'missingControl'},uniquePrevious,moved);
   assert.equal(chain.focused,1,'missing equivalent control focuses the enabled chain field');
   assert.equal(scope.focused,0,'placement summary is not focused while the chain field accepts focus');
   chain.disabled=true;
   focusScope.restore({slot:0,backend:'native:eq',control:'missingControl'},uniquePrevious,moved);
   assert.equal(scope.focused,1,'disabled chain field falls back to the enabled placement summary');
   console.log('PASS: INPUT 0 FX chain/preset rebuilds capture placement focus, restore surviving equivalent controls and fall back to chain/summary without detached focus');
  }
  {
   // Loop-track effect placement reorder/preset rebuilds use the same
   // focus-descriptor/fallback approach: capture the focused placement before
   // detaching/moving nodes, restore the surviving connected control without
   // scrolling, and fall back to the loop chain field or chain preset summary.
   const chainSource=fs.readFileSync(path.join(root,'resources/native/signal-chain.js'),'utf8');
   const focusStart=chainSource.indexOf('  const nodeKey=');
   const focusEnd=chainSource.indexOf('  const ensureRegistrySpans=',focusStart);
   assert(focusStart>=0&&focusEnd>focusStart,'locate production loop FX focus restoration helpers');
   assert(chainSource.includes('const focusRestore=loopFxFocusDescriptor(document.activeElement,groups);'),'loop effect reorder captures focused placement before detaching controls');
   assert(chainSource.includes('if(focusRestore)restoreLoopFxFocus(focusRestore,focusPrevious,focusNext,groups);'),'loop effect reorder restores focus after rebuilding placements');
   assert(chainSource.includes('groups.push({container,track,row,nodes,order:null});'),'loop effect group retains its row for chain-control fallback');
   const focusScope={};
   vm.createContext(focusScope);
   vm.runInContext(chainSource.slice(focusStart,focusEnd)+`
    this.controlKey=loopFxControlKey;
    this.descriptor=loopFxFocusDescriptor;
    this.entry=loopFxFocusEntry;
    this.decision=loopFxFocusDecision;
    this.fallback=loopFxFocusFallback;
    this.restore=restoreLoopFxFocus;`,focusScope);
   const plain=value=>JSON.parse(JSON.stringify(value));
   const makeControl=options=>{const control={disabled:false,focused:0,options:null,dataset:options.dataset||{},id:options.id||'',
    focus(opts){++this.focused;this.options=opts;}};return control;};
   const mainInput=makeControl({id:'loop-3-compressor'}),mainNode={querySelector:selector=>selector==='input'?mainInput:null};
   const eqInput=makeControl({id:'loop-3-eq'}),eqNode={querySelector:selector=>selector==='input'?eqInput:null};
   const mainContainer={id:'loop-fx-container-3',contains:node=>node===mainNode||node===mainInput};
   const chainField=makeControl({id:'chain-field'}),summary=makeControl({id:'chain-summary'});
   const makeRow=(field,select)=>({querySelector:selector=>selector==='[aria-label="Loop FX Chain"]'?field:selector==='select[aria-label="Apply FX Preset"]'?select:null});
   const mainRow=makeRow(chainField,summary);
   const mainGroup={container:mainContainer,track:3,row:mainRow,nodes:new Map([['compressor',mainNode],['eq',eqNode]])};
   const liveInput=makeControl({id:'live-loop-3-eq'}),liveNode={querySelector:selector=>selector==='input'?liveInput:null};
   const liveContainer={id:'live-loop-fx-container-3',contains:node=>node===liveNode||node===liveInput};
   const liveSummary=makeControl({id:'live-summary'}),liveRow=makeRow(null,liveSummary);
   const liveGroup={container:liveContainer,track:3,row:liveRow,nodes:new Map([['eq',liveNode]])};
   assert.deepEqual(plain(focusScope.descriptor(mainInput,[mainGroup,liveGroup])),
    {scope:'loop',track:3,key:'compressor'},'focused loop placement maps to its row scope, track and effect key');
   assert.deepEqual(plain(focusScope.descriptor(liveInput,[mainGroup,liveGroup])),
    {scope:'live-loop',track:3,key:'eq'},'LIVE placement keeps its row scope distinct from the main row');
   assert.equal(focusScope.descriptor(chainField,[mainGroup,liveGroup]),null,'focus outside a loop effect placement is not restored');
   assert.equal(focusScope.controlKey(chainField,mainGroup),'','focused loop chain field is not misread as an effect placement');
   const previous=[{scope:'loop',track:3,key:'eq'},{scope:'loop',track:3,key:'compressor'}];
   const moved=[{scope:'loop',track:3,key:'compressor'},{scope:'loop',track:3,key:'eq'}];
   assert.deepEqual(plain(focusScope.decision({scope:'loop',track:3,key:'compressor'},previous,moved)),
    {scope:'loop',track:3,key:'compressor'},'surviving reordered loop effect restores its focused placement');
   assert.equal(focusScope.decision({scope:'loop',track:3,key:'compressor'},previous,[{scope:'loop',track:3,key:'eq'}]),null,'removed loop placement falls back instead of restoring');
   assert.equal(focusScope.decision({scope:'loop',track:3,key:'compressor'},previous,[{scope:'live-loop',track:3,key:'compressor'}]),null,'different row scope cannot satisfy a surviving placement');
   assert.equal(focusScope.decision({scope:'loop',track:3,key:'missing'},previous,moved),null,'unidentified loop placement key never restores');
   assert.equal(focusScope.fallback(mainRow),chainField,'enabled loop FX chain field is the primary focus fallback');
   chainField.disabled=true;
   assert.equal(focusScope.fallback(mainRow),summary,'disabled chain field falls back to the chain preset summary');
   summary.disabled=true;
   assert.equal(focusScope.fallback(mainRow),null,'no enabled loop chain fallback leaves focus unforced');
   chainField.disabled=false;summary.disabled=false;
   focusScope.restore({scope:'loop',track:3,key:'compressor'},previous,moved,[mainGroup]);
   assert.equal(mainInput.focused,1,'surviving reordered loop placement restores focus');
   assert.equal(mainInput.options?.preventScroll,true,'loop placement focus restoration never scrolls');
   mainInput.focused=0;eqInput.focused=0;chainField.focused=0;
   focusScope.restore({scope:'loop',track:3,key:'eq'},previous,moved,[mainGroup]);
   assert.equal(eqInput.focused,0,'detached loop placement node never receives focus');
   assert.equal(chainField.focused,1,'disconnected surviving loop node falls back to the chain field');
   assert.equal(chainField.options?.preventScroll,true,'loop chain fallback focuses without scrolling');
   chainField.focused=0;summary.focused=0;
   focusScope.restore({scope:'loop',track:3,key:'compressor'},previous,[{scope:'loop',track:3,key:'eq'}],[mainGroup]);
   assert.equal(chainField.focused,1,'removed focused loop placement falls back to the chain field');
   chainField.disabled=true;chainField.focused=0;summary.focused=0;
   focusScope.restore({scope:'loop',track:3,key:'compressor'},previous,[{scope:'loop',track:3,key:'eq'}],[mainGroup]);
   assert.equal(summary.focused,1,'disabled chain field falls back to the chain summary');
   assert.equal(summary.options?.preventScroll,true,'chain summary fallback focuses without scrolling');
   chainField.disabled=false;chainField.focused=0;
   focusScope.restore({scope:'loop',track:3,key:'missing'},[...previous,{scope:'loop',track:3,key:'missing'}],
    [...moved,{scope:'loop',track:3,key:'missing'}],[mainGroup]);
   assert.equal(chainField.focused,1,'missing equivalent loop control falls back to the chain field');
   focusScope.restore({scope:'live-loop',track:3,key:'eq'},[{scope:'live-loop',track:3,key:'eq'}],
    [{scope:'live-loop',track:3,key:'eq'}],[liveGroup]);
   assert.equal(liveInput.focused,1,'LIVE loop placement restores focus to its surviving control');
   assert.equal(liveInput.options?.preventScroll,true,'LIVE loop placement focus restoration never scrolls');
   liveInput.focused=0;liveSummary.focused=0;
   focusScope.restore({scope:'live-loop',track:3,key:'eq'},[{scope:'live-loop',track:3,key:'eq'}],[],[liveGroup]);
   assert.equal(liveSummary.focused,1,'LIVE removed placement falls back to its chain preset summary');
   assert.equal(liveSummary.options?.preventScroll,true,'LIVE chain summary fallback focuses without scrolling');
   // Dual main+LIVE update for the same track: the reversed group loop visits
   // LIVE first. That unrelated changed group must not steal focus from the
   // main placement or fall back to the main chain field; the owning main group
   // then restores the surviving placement without scrolling.
   mainInput.focused=0;mainInput.options=null;liveInput.focused=0;liveInput.options=null;
   chainField.focused=0;summary.focused=0;liveSummary.focused=0;
   const dualGroups=[mainGroup,liveGroup];
   const livePrevious=[{scope:'live-loop',track:3,key:'eq'}],liveNext=[{scope:'live-loop',track:3,key:'eq'}];
   const mainFocus=focusScope.descriptor(mainInput,dualGroups);
   assert.deepEqual(plain(mainFocus),{scope:'loop',track:3,key:'compressor'},'dual main+LIVE update captures the focused main placement');
   focusScope.restore(mainFocus,livePrevious,liveNext,dualGroups);
   assert.equal(liveInput.focused,0,'non-owning LIVE group does not focus its own placement');
   assert.equal(liveSummary.focused,0,'non-owning LIVE group does not fall back to its summary');
   assert.equal(chainField.focused,0,'non-owning LIVE group never steals focus to the main chain field');
   focusScope.restore(mainFocus,previous,moved,dualGroups);
   assert.equal(mainInput.focused,1,'owning main group restores the surviving control after the non-owning rebuild');
   assert.equal(mainInput.options?.preventScroll,true,'dual main+LIVE restoration preserves preventScroll');
   assert.equal(chainField.focused,0,'owning main group restores the placement instead of chain fallback');
   // The symmetric LIVE-owned focus is likewise protected from the main rebuild.
   mainInput.focused=0;liveInput.focused=0;chainField.focused=0;summary.focused=0;liveSummary.focused=0;
   const liveFocus=focusScope.descriptor(liveInput,dualGroups);
   assert.deepEqual(plain(liveFocus),{scope:'live-loop',track:3,key:'eq'},'dual main+LIVE update captures the focused LIVE placement');
   focusScope.restore(liveFocus,previous,moved,dualGroups);
   assert.equal(chainField.focused,0,'non-owning main group never steals focus to its chain field');
   assert.equal(mainInput.focused,0,'non-owning main group does not focus its placement');
   focusScope.restore(liveFocus,livePrevious,liveNext,dualGroups);
   assert.equal(liveInput.focused,1,'owning LIVE group restores the surviving control after the non-owning rebuild');
   assert.equal(liveInput.options?.preventScroll,true,'LIVE-owned dual restoration preserves preventScroll');
   console.log('PASS: loop-track FX chain/preset reorders capture focused placement controls, restore connected survivors and fall back to chain field/summary without detached focus');
  }
  {
   const h=await makeHarness();
   const clickEl=el=>{const event={type:'click',target:el,preventDefault(){},stopPropagation(){}};for(const fn of el.listeners.click||[])fn(event);return event;};
   const keyEl=(el,key,extra={})=>{const event={type:'keydown',key,code:key===' '?'Space':'',target:el,repeat:false,defaultPrevented:false,propagationStopped:false,preventDefault(){event.defaultPrevented=true;},stopPropagation(){event.propagationStopped=true;},...extra};for(const fn of el.listeners.keydown||[])fn(event);return event;};
   const assertNoSideEffects=(calls,refreshes,snapshot)=>{
    assert.equal(h.state.calls.length,calls,'summary navigation sends no mixer or RPC requests');
    assert.deepEqual(h.state.errors,[]);
    assert.equal(h.state.refreshes,refreshes,'summary navigation does not refresh state');
    assert.equal(h.state.snapshot,snapshot,'summary navigation leaves the snapshot untouched');
   };
   assert.equal((h.activeCount.listeners.click||[]).length,1,'strip summary binds one click activation');
   assert.equal((h.scopeActiveCount.listeners.click||[]).length,1,'scope summary binds one click activation');
   assert.equal((h.activeCount.listeners.keydown||[]).length,1,'strip summary binds keyboard activation');
   assert.equal((h.scopeActiveCount.listeners.keydown||[]).length,1,'scope summary binds keyboard activation');
   let snapshot=h.state.snapshot,refreshes=h.state.refreshes,tabClicks=h.state.tabClicks;
   clickEl(h.scopeActiveCount);
   assert.equal(h.state.tabClicks,tabClicks+1,'inactive summary opens the INPUT 0 FX scope tab');
   assert.equal(h.state.scrolls.length,1,'inactive summary scrolls once');
   assert.equal(h.state.scrolls[0].element,h.scopePanel,'inactive summary falls back to the input FX scope panel');
   assert.equal(h.scopePanel.style.scrollMarginTop,'56px','summary scroll uses the existing sticky-header offset');
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.scrolls[0].options)),{behavior:'instant',block:'start'},'summary uses the existing letter-link scroll call');
   assertNoSideEffects(0,refreshes,snapshot);
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:false},
    {slot:1,backend:'native:delay',enabled:true}]}]}});
   const entries=h.api.entries();
   assert(entries.get(1)&&entries.get(1).wrapper,'slot 1 placement wrapper exists for navigation');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','precondition: slot 1 placement is active');
   assert.equal(h.scopeActiveCount.title,'Input 0 FX chain: 1 of 2 placements active','precondition: synchronized title');
   const calls=h.state.calls.length;snapshot=h.state.snapshot;refreshes=h.state.refreshes;tabClicks=h.state.tabClicks;
   let scrolls=h.state.scrolls.length;
   clickEl(h.activeCount);
   assert.equal(h.state.scrolls.length,scrolls+1,'strip summary scrolls once');
   assert.equal(h.state.scrolls.at(-1).element,entries.get(1).wrapper,'strip summary scrolls to the first active placement');
   assert.notEqual(h.state.scrolls.at(-1).element,entries.get(0).wrapper,'strip summary skips the bypassed placement');
   assert.equal(entries.get(1).wrapper.style.scrollMarginTop,'56px','active placement scroll uses the existing sticky-header offset');
   assert.equal(h.state.tabClicks,tabClicks+1,'strip summary opens the INPUT 0 FX scope tab');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','strip summary preserves text synchronization');
   assert.equal(h.activeCount.dataset.enabled,'true','strip summary preserves active-state flag');
   assert.equal(h.activeCount.title,'Input 0 FX chain: 1 of 2 placements active','strip summary preserves title synchronization');
   assert.equal(h.scopeActiveCount.textContent,'1/2 ACTIVE');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true');
   assert.equal(h.scopeActiveCount.title,'Input 0 FX chain: 1 of 2 placements active');
   assertNoSideEffects(calls,refreshes,snapshot);
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:true},
    {slot:1,backend:'native:delay',enabled:true}]}]}});
   snapshot=h.state.snapshot;refreshes=h.state.refreshes;tabClicks=h.state.tabClicks;scrolls=h.state.scrolls.length;
   clickEl(h.scopeActiveCount);
   assert.equal(h.state.scrolls.length,scrolls+1,'scope summary scrolls once');
   assert.equal(h.state.scrolls.at(-1).element,h.api.entries().get(0).wrapper,'scope summary scrolls to the first active placement in slot order');
   assert.equal(h.state.tabClicks,tabClicks+1,'scope summary opens the INPUT 0 FX scope tab');
   assertNoSideEffects(calls,refreshes,snapshot);
   snapshot=h.state.snapshot;refreshes=h.state.refreshes;tabClicks=h.state.tabClicks;scrolls=h.state.scrolls.length;
   const enter=keyEl(h.scopeActiveCount,'Enter');
   assert(enter.defaultPrevented&&enter.propagationStopped,'Enter activation prevents default and stops global shortcut routing');
   assert.equal(h.state.scrolls.length,scrolls+1,'Enter activates the summary');
   assert.equal(h.state.tabClicks,tabClicks+1,'Enter opens the INPUT 0 FX scope tab');
   const space=keyEl(h.activeCount,' ');
   assert(space.defaultPrevented&&space.propagationStopped,'Space activation prevents default and stops global transport routing');
   assert.equal(h.state.scrolls.length,scrolls+2,'Space activates the summary');
   assert.equal(h.state.tabClicks,tabClicks+2,'Space opens the INPUT 0 FX scope tab');
   const repeat=keyEl(h.scopeActiveCount,'Enter',{repeat:true});
   assert(repeat.defaultPrevented&&repeat.propagationStopped,'repeated activation keydown stays suppressed locally');
   assert.equal(h.state.scrolls.length,scrolls+2,'repeated keydown does not scroll again');
   assert.equal(h.state.tabClicks,tabClicks+2,'repeated keydown does not click the tab again');
   const other=keyEl(h.activeCount,'a');
   assert(!other.defaultPrevented&&!other.propagationStopped,'unrelated keys still propagate to global shortcuts');
   assert.equal(h.state.scrolls.length,scrolls+2,'unrelated key does not activate the summary');
   assertNoSideEffects(calls,refreshes,snapshot);
   console.log('PASS: INPUT 0 FX active-placement summaries are keyboard-accessible buttons that open the input scope tab and scroll to the first active placement with no dispatch side effects');
  }
  {
   const h=await makeHarness();
   let deliverStale=null;
   h.api.queueSnapshot(new Promise(resolve=>{deliverStale=resolve;}));
   const polling=h.api.poll();
   await h.api.setEnabled(1,'native:delay',true);
   deliverStale({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:false},
    {slot:1,backend:'native:delay',enabled:false}]}]}});
   await polling;
   assert.equal(h.api.effectiveEnabled(1,'native:delay',false),true,'settled pre-fence intent remains active');
   assert.equal(h.activeCount.textContent,'1/2 ACTIVE','pre-fence summary still shows the active intent');
   assert.equal(h.scopeActiveCount.dataset.enabled,'true','pre-fence scope summary still shows active state');
   const calls=h.state.calls.length,refreshes=h.state.refreshes,tabClicks=h.state.tabClicks,scrolls=h.state.scrolls.length,snapshot=h.state.snapshot;
   const click={type:'click',target:h.scopeActiveCount,preventDefault(){},stopPropagation(){}};
   for(const fn of h.scopeActiveCount.listeners.click||[])fn(click);
   assert.equal(h.state.scrolls.length,scrolls+1,'pre-fence summary activation scrolls once');
   assert.equal(h.state.scrolls.at(-1).element,h.api.entries().get(1).wrapper,'pre-fence summary targets the effective active placement');
   assert.equal(h.state.tabClicks,tabClicks+1,'pre-fence summary opens the input scope tab');
   assert.equal(h.state.calls.length,calls,'pre-fence summary activation sends no mixer or RPC requests');
   assert.deepEqual(h.state.errors,[]);
   assert.equal(h.state.refreshes,refreshes,'pre-fence summary activation does not refresh');
   assert.equal(h.state.snapshot,snapshot,'pre-fence summary activation leaves snapshot untouched');
   console.log('PASS: INPUT 0 FX active-placement summary navigation follows effective pre-fence state without mutating or dispatching');
  }
  {
   const baseSnapshot=generation=>({generation,chainPresets:[
    {name:'Vocal Air',order:'QCD'},
    {name:'Ignored letter',order:'R'},
    {name:'Master Glue',order:'TT'}],
    mixer:{presets:[{id:4,name:'My Full'}],inputs:[{fxSlots:[
     {slot:0,backend:'native:eq',enabled:true},
     {slot:1,backend:'native:compressor',enabled:false},
     {slot:2,backend:'native:delay',enabled:true}]}]}});
   const h=await makeHarness();
   await h.setSnapshot(baseSnapshot(7));
   const {strip,scope}=h.api.chainPresetControls();
   const expectedOptions=[['','CHAIN PRESET'],['factory:Vocal Air','[CHAIN] Vocal Air'],['factory:Ignored letter','[CHAIN] Ignored letter'],['factory:Master Glue','[CHAIN] Master Glue'],['preset:4','[CHAIN] My Full']];
   for(const [name,select] of [['strip',strip],['scope',scope]]){
    assert.deepEqual(JSON.parse(JSON.stringify(flattenSelectOptions(select).map(option=>[option.value,option.textContent]))),expectedOptions,name+' chain preset options mirror native chain and full presets');
    assert.equal(select.disabled,false,name+' chain preset selector is enabled with active input FX');
    assert.equal(select.title,'Load chain order only; keep current effect settings',name+' chain preset selector keeps the order-only title');
    assert.equal(select.value,'',name+' chain preset selector starts at the placeholder');
   }
   assert.equal(h.api.chainInput().value,'QCD','native chain order is displayed on the strip');
   assert.equal(h.state.calls.length,0,'initial input snapshot sends no mixer request');
   const snapshotBefore=JSON.stringify(h.state.snapshot);
   h.state.errors.length=0;
   h.api.setActiveElement(scope);
   scope.value='TT';
   const pendingOrder=scope.listeners.change[0]();
   assert.equal(scope.value,'','scope chain preset selector resets immediately after a choice');
   assert.equal(strip.value,'','strip chain preset selector shares the placeholder reset');
   await pendingOrder;
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'chain',inputId:0,generation:7,order:'TT'},'scope chain preset order selection reuses the exact chain request');
   assert.equal(JSON.stringify(h.state.snapshot),snapshotBefore,'accepted scope chain choice leaves the snapshot unchanged');
   assert.deepEqual(h.state.errors,[],'accepted scope chain choice emits no notify error');
   assert.equal(h.api.activeElement(),scope,'accepted scope chain choice keeps selector focus');
   await h.setSnapshot(baseSnapshot(7));
   assert.equal(h.api.chainInput().value,'QCD','snapshot refresh restores authoritative native chain order');
   assert.equal(scope.value,'');assert.equal(strip.value,'');
   scope.value='preset:4';
   await scope.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'applyChainPreset',inputId:0,generation:7,presetId:4},'scope chain preset choice reuses the exact applyChainPreset request');
   assert.equal(scope.value,'','scope preset choice resets selector');
   assert.equal(strip.value,'','strip selector shares preset choice reset');
   assert.equal(h.api.rejected(),false,'accepted scope preset choice keeps chain state accepted');
   // Rejected scope choice restores the native chain order and preserves focus.
   h.setRpc(async()=>({ok:false,error:'Input mixer command rejected'}));
   h.api.setActiveElement(scope);
   scope.value='QCD';
   await scope.listeners.change[0]();
   assert.equal(h.state.errors.at(-1),'Input mixer command rejected','rejected scope chain choice surfaces the native error');
   assert.equal(h.api.rejected(),true,'rejected scope chain choice marks the chain for restore');
   assert.equal(scope.value,'');assert.equal(strip.value,'');
   assert.equal(h.api.chainInput().value,'QCD','rejected scope chain choice restores the native chain order');
   assert.equal(h.api.activeElement(),scope,'rejected scope chain choice preserves selector focus');
   // Focused chain draft survives sync; local rejection restores even while focused.
   h.api.setActiveElement(h.api.chainInput());
   h.api.chainInput().value='Q';
   h.api.chainInput().listeners.input[0]();
   const callsBeforeDraft=h.state.calls.length;
   h.api.syncInputFxStrip(true);
   assert.equal(h.api.chainInput().value,'Q','focused chain draft is preserved by strip/scope sync');
   assert.equal(scope.value,'','focused chain draft sync leaves the scope selector at the placeholder');
   h.api.chainInput().value='R';
   await h.api.chainInput().listeners.change[0]();
   assert.equal(h.state.calls.length,callsBeforeDraft,'rejected focused chain input sends no mixer request');
   assert.equal(h.api.rejected(),true,'rejected focused chain input marks restore');
   assert.equal(h.api.chainInput().value,'QCD','rejected focused chain input restores the native order');
   assert(h.state.errors.at(-1).startsWith('Use up to eleven input effect letters: '),'rejected chain input reports allowed letters');
   h.api.syncInputFxStrip(false);
   assert(scope.disabled&&strip.disabled,'scope and strip chain preset selectors disable together');
   h.api.syncInputFxStrip(true);
   assert(!scope.disabled&&!strip.disabled,'scope and strip chain preset selectors enable together');
   // Rapid scope choices keep exact requests and stale rejection fencing.
   const pending=[];
   h.setRpc(()=>new Promise(resolve=>pending.push(resolve)));
   const callsBeforeRapid=h.state.calls.length;
   h.api.setActiveElement(scope);
   scope.value='QCD';
   const first=scope.listeners.change[0]();
   scope.value='preset:4';
   const second=scope.listeners.change[0]();
   assert.equal(h.state.calls.length,callsBeforeRapid+2,'rapid scope choices send both guarded requests');
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.slice(-2).map(request=>({operation:request.operation,action:request.action,order:request.order,presetId:request.presetId,generation:request.generation,inputId:request.inputId})))),
    [{operation:'mixer',action:'chain',order:'QCD',generation:7,inputId:0},{operation:'mixer',action:'applyChainPreset',presetId:4,generation:7,inputId:0}],'rapid scope choices keep exact request shapes');
   pending[0]({ok:false,error:'stale rejection'});await first;
   assert.equal(h.api.rejected(),false,'stale earlier scope rejection cannot mark the newer choice rejected');
   assert.equal(scope.value,'');assert.equal(strip.value,'');
   pending[1]({ok:true});await second;
   assert.equal(h.api.rejected(),false,'newer scope choice acceptance remains authoritative');
   assert.equal(h.api.activeElement(),scope,'rapid scope choices preserve selector focus');
   // Generation change retires an in-flight scope choice without overwriting a focused draft.
   const stale=[];
   h.setRpc(()=>new Promise(resolve=>stale.push(resolve)));
   scope.value='QCD';
   const fenced=scope.listeners.change[0]();
   await h.setSnapshot(baseSnapshot(8));
   h.api.setActiveElement(h.api.chainInput());
   h.api.chainInput().value='TT';
   h.api.chainInput().listeners.input[0]();
   const callsAfterFence=h.state.calls.length;
   stale[0]({ok:false,error:'late stale rejection'});await fenced;
   assert.equal(h.state.calls.length,callsAfterFence,'stale scope reply sends no follow-up request');
   assert.equal(h.api.rejected(),false,'generation change retires stale scope rejection');
   assert.equal(h.api.chainInput().value,'TT','stale reply leaves the focused chain draft untouched');
   console.log('PASS: INPUT 0 FX scope chain preset selector shares option catalog, exact chain/applyChainPreset requests, rejection restore, focused draft and rapid/generation fencing with the strip selector');
  }
  {
   // Factory chain presets are applicability-checked against the shared catalog
   // and the four-placement INPUT 0 limit. Inapplicable orders stay listed with
   // unchanged labels but are marked disabled in BOTH selectors; an applicable
   // one still dispatches the exact existing chain request.
   const h=await makeHarness();
   await h.setSnapshot({generation:7,chainPresets:[
    {name:'Applicable Four',order:'QCDT'},
    {name:'Has Reverse',order:'QR'},
    {name:'Too Long',order:'QCDTBQCDTBQC'}],mixer:{inputs:[{fxSlots:[]}]}});
   const {strip,scope}=h.api.chainPresetControls();
   for(const [name,select] of [['strip',strip],['scope',scope]]){
    const option=value=>flattenSelectOptions(select).find(entry=>entry.value===value);
    assert.equal(option('factory:Applicable Four').disabled,false,name+' marks a catalog-only <=11 factory preset applicable');
    assert.equal(option('factory:Has Reverse').disabled,true,name+' marks a factory preset containing a loop-only letter unavailable');
    assert.equal(option('factory:Too Long').disabled,true,name+' marks a >11-placement factory preset unavailable');
    assert.equal(option('factory:Applicable Four').textContent,'[CHAIN] Applicable Four',name+' keeps the applicable factory label unchanged');
    assert.equal(option('factory:Has Reverse').textContent,'[CHAIN] Has Reverse',name+' keeps the inapplicable factory label unchanged');
    assert(option('factory:Has Reverse').title.includes('loop-only R'),name+' explains the loop-only letter in the title');
    assert(option('factory:Too Long').title.includes('more than eleven placements'),name+' explains the placement limit in the title');
    assert.equal(option('factory:Applicable Four').title,'Chain order only: QCDT',name+' keeps the order-only title for applicable presets');
   }
   strip.value='factory:Applicable Four';
   await strip.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'chain',inputId:0,generation:7,order:'QCDT'},
    'applying an applicable factory preset still sends the exact existing chain-only request');
   assert.equal(strip.value,'','applicable factory choice resets the strip selector');
   assert.equal(scope.value,'','applicable factory choice resets the scope selector');
   console.log('PASS: INPUT 0 chain preset selectors mark only inapplicable factory orders disabled while applicable ones keep the exact chain request');
  }
  {
   // The native snapshot catalog mixes factory entries (kind "factory") with the
   // shared user chain library (kind "user", stable id); the mixer library
   // repeats the same user entries. Each preset must be listed once: factory
   // keeps its historical name request, user entries use applyUserChainPreset
   // with the stable id instead of a doomed manual order request.
   const h=await makeHarness();
   const user={id:9,name:'Mine',order:'QC'};
   await h.setSnapshot({generation:7,chainPresets:[
    {kind:'factory',name:'Vocal Air',order:'QCD'},
    {kind:'user',id:9,name:'Mine',order:'QC'}],
    mixer:{chainPresets:[{...user}],inputs:[{fxSlots:[]}]}});
   const {strip,scope}=h.api.chainPresetControls();
   for(const [name,select] of [['strip',strip],['scope',scope]]){
    assert.deepEqual(JSON.parse(JSON.stringify(flattenSelectOptions(select).map(option=>[option.value,option.textContent]))),
     [['','CHAIN PRESET'],['factory:Vocal Air','[CHAIN] Vocal Air'],['chain:9','[CHAIN] Mine']],name+' lists each factory/user preset exactly once');
    assert.equal(flattenSelectOptions(select).filter(option=>option.value!=='').length,2,name+' has no duplicated user entry');
   }
   strip.value='chain:9';
   await strip.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'applyUserChainPreset',inputId:0,generation:7,presetId:9},
    'user chain option dispatches the stable-id applyUserChainPreset request');
   strip.value='factory:Vocal Air';
   await strip.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'chain',inputId:0,generation:7,order:'QCD'},
    'factory chain option keeps its historical order request');
   console.log('PASS: INPUT 0 chain preset selectors list shared user presets once with id-based applyUserChainPreset routing and keep factory order requests');
  }
  {
   // Loop chain preset selector: user options keep their id-based value even
   // when the catalog is renamed, so a stable option count cannot retain a
   // stale label. The selected value is then parsed by the production sender.
   const document={activeElement:null,getElementById:()=>null,
    createElement:tag=>{assert.equal(tag,'option');return {value:'',textContent:'',title:''};}};
   const scopeContext={document,window:{}};
   vm.createContext(scopeContext);
   vm.runInContext(fs.readFileSync(path.join(root,'resources/native/signal-chain.js'),'utf8'),scopeContext);
   const listeners={};
   const select={isConnected:true,options:[{value:'',textContent:'CHAIN PRESET'}],dataset:{},disabled:false,value:'',title:'',
    append(option){this.options.push(option);},remove(index){this.options.splice(index,1);},
    addEventListener(type,fn){(listeners[type]??=[]).push(fn);}};
   const row={querySelector:selector=>selector==='select[aria-label="Apply FX Preset"]'?select:null};
   let snapshot={generation:7,audioReady:true,chainPresets:[{id:9,name:'Mine',order:'QC'}],
    tracks:[{signalChain:'QC',clearEpoch:1}]};
   const choices=[];
   const ui=scopeContext.window.AionSignalChainUI({current:()=>snapshot,enqueue:()=>{},
    enqueuePreset:(track,preset,intent)=>choices.push({track,preset,intent}),select:()=>{}});
   ui.bindRow(row,0);
   ui.update();
   assert.deepEqual(select.options.map(option=>[option.value,option.textContent]),
    [['','CHAIN PRESET'],['user:9','[CHAIN] Mine']],'user preset option keeps its id-based value');
   snapshot={...snapshot,chainPresets:[{id:9,name:'Renamed',order:'QC'}]};
   ui.update();
   assert.deepEqual(select.options.map(option=>[option.value,option.textContent]),
    [['','CHAIN PRESET'],['user:9','[CHAIN] Renamed']],'rename refreshes the label without changing the id-based value');
   select.value='user:9';
   for(const fn of listeners.change||[])fn({stopPropagation(){}});
   assert.equal(choices.length,1,'the loop selector enqueues exactly one preset choice');
   assert.equal(choices[0].track,0);assert.equal(choices[0].preset,'user:9');
   const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
   const from=looper.indexOf('        async function sendChainPreset('),to=looper.indexOf('        async function sendFullPreset(',from);
   assert(from>=0&&to>from,'locate production chain preset send');
   const calls=[];
   const sendContext={signalChain:{presetStarted:()=>calls.push('start'),presetSettled:()=>calls.push('settle')},
    enabled:()=>true,snapshot:{generation:7},error:'',pending:null,
    rpc:async request=>{calls.push(request);return {ok:true,requestId:101};}};
   const send=vm.runInNewContext(looper.slice(from,to)+'\nsendChainPreset',sendContext);
   const sent=send(choices[0].track,choices[0].preset,choices[0].intent);
   for(let n=0;n<10&&!sendContext.pending;++n)await Promise.resolve();
   assert(sendContext.pending,'the production sender waits for its native receipt');
   sendContext.pending.resolve();await sent;
   const request=calls.find(entry=>entry&&entry.operation);
   assert.deepEqual(JSON.parse(JSON.stringify({operation:request.operation,action:request.action,track:request.track,presetId:request.presetId,generation:request.generation})),
    {operation:'signalChain',action:'presetById',track:0,presetId:9,generation:7},'user option dispatches the exact stable-id presetById request');
   assert.equal(typeof request.expiresAt,'number','presetById keeps its bounded expiry');
   assert.deepEqual(calls.filter(entry=>typeof entry==='string'),['start','settle'],'the sender settles its GUI intent exactly once');
   console.log('PASS: loop chain preset selector keeps id-based user options, refreshes renamed labels and dispatches the exact presetById request');
  }
  {
   // A native ZigZ slot renders through the shared regular zigZ panel, and a
   // native backend this UI does not know is preserved and blocks chain edits
   // atomically instead of being silently truncated by an unchanged submit.
   const h=await makeHarness();
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:true},
    {slot:1,backend:'native:zigZ',enabled:true,preset:'slow-pan',parameters:{rate:0.5,depth:0.8,phase:0}},
    {slot:2,backend:'native:future',enabled:false}]}]}});
   assert.equal(h.api.chainInput().value,'QZ?','chain display keeps ZigZ and marks an unknown native slot');
   assert(h.api.chainInput().title.includes('native:future'),'unknown placement is named on the chain field');
   const entries=h.api.entries();
   assert.equal(entries.get(1).meta.key,'zigZ','native ZigZ slot gets the regular zigZ placement');
   assert.equal(entries.get(2).meta,null,'unknown native slot keeps an explicit unavailable placement');
   assert(entries.get(2).status.textContent.includes('preserved'),'unknown placement states that it is preserved');
   const links=h.api.links().children.filter(holder=>holder.dataset.placed&&holder.dataset.placed!=='false').map(holder=>[holder.children[1].dataset.letter,holder.children[1].dataset.backend,holder.children[1].dataset.unavailable||'']);
   assert.deepEqual(JSON.parse(JSON.stringify(links)),[
    ['Q','native:eq',''],
    ['Z','native:zigZ',''],
    ['','native:future','true']],'link row keeps known letters and shows an unknown slot');
   const fullRow=h.api.links().children.filter(holder=>!holder.dataset.unavailable).map(holder=>[holder.children[1].textContent,holder.children[1].dataset.letter]);
   assert.deepEqual(JSON.parse(JSON.stringify(fullRow)),[
    ['eQ','Q'],['zigZ','Z']],'only chain members appear, in chain order with their regular colored names');
   h.setRpc(async()=>({ok:true}));
   const reverbKey=h.api.links().children.find(holder=>holder.dataset.effectKey==='reverb');
   assert.equal(reverbKey,undefined,'an omitted effect has no strip link or checkbox');
   await h.api.addPlacement({name:'Reverb',backend:'native:reverb'});
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:3,backend:'native:reverb',expectedBackend:'empty',enabled:true},
    'the existing explicit placement path still adds into the first empty slot atomically');
   const zig=h.api.createTarget({key:'zigZ',backend:'native:zigZ'},1);
   await zig.dispatch('set',{parameter:'depth',value:0.4});
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:1,backend:'native:zigZ',expectedBackend:'native:zigZ',parameters:{depth:0.4}},
    'zigZ parameter edit targets its own input slot');
   await zig.dispatch('preset',{preset:'fast-chop'});
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:1,backend:'native:zigZ',expectedBackend:'native:zigZ',preset:'fast-chop'},
    'zigZ preset applies to its own input slot');
   let calls=h.state.calls.length;
   h.api.chainInput().value='QZ';
   await h.api.chainInput().listeners.change[0]();
   assert.equal(h.state.calls.length,calls,'chain edit while an unknown slot exists sends no request');
   assert(h.state.errors.at(-1).includes('cannot represent')&&h.state.errors.at(-1).includes('native:future'),'rejected chain edit explains the preserved unknown slot');
   assert.equal(h.api.chainInput().value,'QZ?','rejected chain edit restores the full displayed order');
   entries.get(2).clear.listeners.click[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'fx',inputId:0,generation:7,slot:2,backend:'empty',expectedBackend:'native:future'},
    'unknown placement is individually clearable with its expected backend guard');
   await h.setSnapshot({generation:7,mixer:{inputs:[{fxSlots:[
    {slot:0,backend:'native:eq',enabled:true},
    {slot:1,backend:'native:zigZ',enabled:true,preset:'slow-pan'}]}]}});
   calls=h.state.calls.length;
   h.api.chainInput().value='ZQ';
   await h.api.chainInput().listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),
    {operation:'mixer',action:'chain',inputId:0,generation:7,order:'ZQ'},
    'chain editing resumes with ZigZ after the unknown slot is cleared');
   console.log('PASS: INPUT 0 ZigZ placement renders from the shared catalog and unknown native slots are preserved, individually clearable and never truncated by chain edits');
  }
  {
   const h=await makeHarness();
   h.setRpc(async()=>({ok:true}));
   const reply=await h.eqTarget().dispatch('preset',{preset:'Drums'});
   assert.equal(reply.ok,true,'input EQ preset dispatches through the regular placement command');
   assert.deepEqual(JSON.parse(JSON.stringify(h.state.calls.at(-1))),{
    operation:'mixer',action:'fx',inputId:0,generation:7,slot:0,backend:'native:eq',expectedBackend:'native:eq',
    preset:'Drums'
   },'input EQ preset sends the native preset name to its own placement');
   const beforeUnknown=h.state.calls.length;
   const unknown=await h.eqTarget().dispatch('preset',{preset:'Unknown'});
   assert.equal(unknown.ok,false);
   assert.equal(h.state.calls.length,beforeUnknown,'unknown input EQ preset sends no native request');
   const h2=await makeHarness();
   h2.setRpc(async()=>({ok:true}));
   await h2.setSnapshot({generation:7,chainPresets:[{name:'Long',order:'QCDTBQCDTBQC'},{name:'Vocal Air',order:'QCD'}],mixer:{inputs:[{fxSlots:[]}]}});
   const {strip}=h2.api.chainPresetControls();
   strip.value='factory:Vocal Air';
   await strip.listeners.change[0]();
   assert.deepEqual(JSON.parse(JSON.stringify(h2.state.calls.at(-1))),{operation:'mixer',action:'chain',inputId:0,generation:7,order:'QCD'},'factory chain preset selection resolves and sends its exact canonical order');
   const beforeLong=h2.state.calls.length;
   strip.value='factory:Long';
   await strip.listeners.change[0]();
   assert.equal(h2.state.calls.length,beforeLong,'unsupported factory chain preset sends no truncated request');
   assert(h2.state.errors.at(-1).startsWith('Use up to eleven input effect letters: ')&&h2.state.errors.at(-1).includes('unavailable on inputs'),'unsupported factory chain preset surfaces an honest input capacity/backend message');
   assert.equal(h2.api.chainInput().value,'','rejected unsupported factory chain preset keeps the authoritative native chain');
  }
  {
   // Hosted bypass checkbox is checked=bypass, so a click must request the new
   // checked state in both directions and reflect native status/disabled state.
   const hostedSnapshot=(bypass,status='ready')=>({generation:7,mixer:{inputs:[{
    fxSlots:[],chainOrder:'[C1]',
    hostedEffects:[{placementId:9,reference:'C1',status,bypass}]}]}});
   const h=await makeHarness();
   await h.setSnapshot(hostedSnapshot(false));
   const hostedToggle=()=>{
    const holder=h.api.links().children.find(entry=>entry.dataset.hosted==='true');
    assert(holder,'hosted placement renders a strip row');
    assert.equal(holder.dataset.placementId,'9');
    return {holder,toggle:holder.children[0],link:holder.children[1]};
   };
   let row=hostedToggle();
   assert.equal(row.toggle.checked,false,'unbypassed hosted checkbox starts unchecked');
   assert.equal(row.toggle.disabled,false);
   assert.equal(row.link.textContent,'[C1]');
   h.setRpc(async()=>({ok:true}));
   row.toggle.checked=true;
   await row.toggle.listeners.change[0]();
   let request=h.state.calls.at(-1);
   assert.deepEqual(JSON.parse(JSON.stringify({operation:request.operation,action:request.action,
    placementId:request.placementId,bypass:request.bypass,generation:request.generation})),
    {operation:'hostedEffect',action:'bypass',placementId:9,bypass:true,generation:7},
    'clicking unchecked hosted checkbox requests bypass=true');
   assert.equal(typeof request.expiresAt,'number','hosted bypass keeps its bounded expiry');
   await h.setSnapshot(hostedSnapshot(true));
   row=hostedToggle();
   assert.equal(row.toggle.checked,true,'accepted native bypass keeps hosted checkbox checked');
   assert(row.link.title.includes('ready')&&row.link.title.includes('BYPASSED'),'accepted bypass updates hosted status tooltip');
   row.toggle.checked=false;
   await row.toggle.listeners.change[0]();
   request=h.state.calls.at(-1);
   assert.deepEqual(JSON.parse(JSON.stringify({operation:request.operation,action:request.action,
    placementId:request.placementId,bypass:request.bypass,generation:request.generation})),
    {operation:'hostedEffect',action:'bypass',placementId:9,bypass:false,generation:7},
    'clicking checked hosted checkbox requests bypass=false');
   await h.setSnapshot(hostedSnapshot(false));
   row=hostedToggle();
   assert.equal(row.toggle.checked,false,'accepted native unbypass keeps hosted checkbox unchecked');
   assert(!row.link.title.includes('BYPASSED'),'unbypassed tooltip clears BYPASSED');
   await h.setSnapshot(hostedSnapshot(true,'missing'));
   row=hostedToggle();
   assert.equal(row.toggle.checked,true,'missing hosted placement keeps its saved bypass flag');
   assert.equal(row.toggle.disabled,true,'missing hosted placement disables bypass clicks');
   assert.equal(h.state.errors.length,0,'successful hosted bypass requests emit no notify errors');
  }
  console.log('PASS: input FX bypass intents cover rapid double toggles from both states, stale pre-fence retention, post-fence expiry, accepted mutation/preset clearing and failed-toggle rollback');
 }
 {
  const updateStart=source.indexOf('            {\n                const strip=snapshot.mixer?.inputs?.[0];');
  const updateEnd=source.indexOf('            {\n                const state=snapshot.masterRecordState',updateStart);
  assert(updateStart>=0&&updateEnd>updateStart,'locate production mixer UI update');
  const updateBlock=source.slice(updateStart,updateEnd);
  const makeEl=()=>({value:'',textContent:'',style:{},attrs:{},disabled:false,setAttribute(name,value){this.attrs[name]=value;}});
  const inputSource=makeEl(),inputLoopTap=makeEl(),inputTrim=makeEl(),inputTrimValue=makeEl(),inputFader=makeEl(),
   inputFaderValue=makeEl(),inputPan=makeEl(),inputPanValue=makeEl(),inputMute=makeEl(),
   inputSolo=makeEl(),monitorLevel=makeEl(),monitorLevelValue=makeEl(),inputMeterLine=makeEl(),
   inputCaptureIndicator=makeEl(),inputCaptureWarning=makeEl();
  const makeEdit=element=>({update(value,bound){if(updateContext.document.activeElement!==element||bound)element.value=value;}});
  const inputTrimMidi=makeEdit(inputTrim),inputFaderMidi=makeEdit(inputFader),inputPanMidi=makeEdit(inputPan);
  const syncs=[],renders=[];
  const updateContext={document:{activeElement:null},snapshot:{},active:true,
   syncInputFxStrip:active=>syncs.push(active),renderInputFxPanels:active=>renders.push(active),
   inputSource,inputLoopTap,inputTrim,inputTrimValue,inputFader,inputFaderValue,inputPan,inputPanValue,
   inputMute,inputSolo,monitorLevel,monitorLevelValue,inputMeterLine,
   inputTrimMidi,inputFaderMidi,inputPanMidi,
   inputCaptureIndicator,inputCaptureWarning};
  vm.createContext(updateContext);
  updateContext.snapshot={mixer:{monitorLevel:0.5,inputs:[
    {sourceMode:'mono-right',trim:0.75,fader:1.25,pan:3.0,mute:true,solo:false,loopCaptureTap:'dry',fxSlots:[]}]},
   inputMonitor:false,masterRecordState:'idle',
   inputMeter:{peak:0.5,clipped:false},recordMeter:{peak:0,clipped:true}};
  vm.runInContext('{'+updateBlock+'}',updateContext);
  assert.deepEqual(syncs,[true]);assert.deepEqual(renders,[true]);
  assert.equal(inputSource.value,'mono-right');
  assert.equal(inputLoopTap.value,'dry','unfocused selector refreshes to native loop capture tap');
  assert.equal(inputTrim.value,0.75);assert.equal(inputTrimValue.textContent,'0.75');
  assert.equal(inputFader.value,1.25);assert.equal(inputFaderValue.textContent,'1.25');
  assert.equal(inputPan.value,3);assert.equal(inputPanValue.textContent,'3.0');
  assert.equal(inputMute.attrs['aria-pressed'],'true');assert.equal(inputMute.style.background,'#f00');
  assert.equal(inputSolo.attrs['aria-pressed'],'false');assert.equal(inputSolo.style.background,'#222');
  assert.equal(monitorLevel.value,0.5);assert.equal(monitorLevelValue.textContent,'0.50');
  assert.equal(inputMeterLine.textContent,'INPUT METER | -6.0 dBFS');
  assert.equal(inputCaptureWarning.textContent,'','muted unmonitored input has no warning');
  assert.equal(inputCaptureWarning.hidden,true);
  assert.equal(inputCaptureIndicator.textContent,'','idle master has no capture indicator');
  assert.equal(inputCaptureIndicator.hidden,true);
  updateContext.document.activeElement=inputTrim;
  updateContext.active=false;
  updateContext.snapshot={mixer:{monitorLevel:0.75,inputs:[
    {sourceMode:'mono-left',trim:0.25,fader:0.5,pan:8.0,mute:false,solo:true,loopCaptureTap:'wet',fxSlots:[]}]},
   inputMonitor:false,masterRecordState:'recording',
   inputMeter:{peakLeft:0.25,peakRight:0.125},recordMeter:{peak:0.001,clipped:false}};
  vm.runInContext('{'+updateBlock+'}',updateContext);
  assert.equal(inputTrim.value,0.75,'focused trim keeps its local slider value');
  assert.equal(inputTrimValue.textContent,'0.75','focused trim keeps its local readout');
  assert.equal(inputSource.value,'mono-left');assert.equal(inputLoopTap.value,'wet');
  assert.equal(inputFader.value,0.5);assert.equal(inputPan.value,8);
  assert.equal(inputMute.attrs['aria-pressed'],'false');assert.equal(inputSolo.attrs['aria-pressed'],'true');
  assert.equal(inputMeterLine.textContent,'INPUT METER | -12.0 dBFS');
  assert(inputCaptureWarning.textContent.includes('INPUT UNMONITORED BUT RECORDED')&&inputCaptureWarning.textContent.includes('active master take'),'active take warns about unmonitored recorded input');
  assert.equal(inputCaptureWarning.hidden,false);
  assert(inputCaptureIndicator.textContent.includes('CAPTURE')&&inputCaptureIndicator.textContent.includes('unmonitored input'),'recording shows unmonitored capture indicator');
  assert.deepEqual(syncs,[true,false]);assert.deepEqual(renders,[true,false]);
  console.log('PASS: native INPUT strip controls/meters bridge shared effect panel updates, snapshot refresh, focused-slider ownership and dBFS/clip/warning display');
 }
})().catch(error=>{console.error(error);process.exitCode=1;});

// Effects Controls input tab/scope controller and shared regular input panels.
(async()=>{
 const equalizer=fs.readFileSync(path.join(root,'resources/native/equalizer.js'),'utf8');
 {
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
  const context={document,tabs,container,panel:{dragging:()=>!!context.drag},drag:null,
   track:0,inputId:null,alive:true,selectionSequence:0,selectionPending:false,selectionFence:0,
   loopTabs:[],inputTabs:new Map(),externalScopes:new Map(),externalScope:null,window:{AionFxNavigation:{addReturn(){}}},inputTabKey:'',notify:()=>{},
   rpc:request=>{rpcCalls.push(request);return Promise.resolve({ok:true,revision:1});}};
  vm.createContext(context);
  vm.runInContext(scopeBlock+'\n'+selectBlock+`
   let updateCalls=0;
   function update(){++updateCalls;applyScope();}
   this.__fxScope={select,selectInput,syncInputTabs,applyScope,state:()=>({track,inputId,updateCalls}),setDrag:value=>{drag=value;}};`,context);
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
  assert.equal(inputTab.title,'INPUT 0 effects controls','input tab uses the common track-tab naming');
  assert.equal(inputTab.attrs['aria-label'],'InputId 0 input effects controls','input tab keeps a scope-labelled accessible name');
  api.syncInputTabs({mixer:{inputs:[{inputId:0,sourceMode:'mono-left'}]}});api.applyScope();
  assert.equal(tabs.children.length,21,'unchanged actual input list does not duplicate the input tab');
  assert(tabs.children[20]===inputTab,'repeated snapshots keep the same input tab element');
  const state=()=>JSON.parse(JSON.stringify(api.state()));
  inputTab.click();
  assert.deepEqual(state(),{track:0,inputId:0,updateCalls:1},'selecting the input tab enters input scope without changing the selected loop track');
  assert.equal(rpcCalls.length,0,'input tab selection sends no native midiConfig request');
  assert.equal(panel.style.display,'block','selected input tab shows the input FX panel');
  assert.equal(moduleElement.style.display,'none','selected input tab hides loop track effect modules');
  assert.equal(otherElement.style.display,'none','selected input tab hides all other loop track effect modules');
  assert(inputTab.classList.contains('active')&&!tabs.children[0].classList.contains('active'),'input tab becomes the only active Effects Controls tab');
  api.selectInput(99);
  assert.deepEqual(state(),{track:0,inputId:0,updateCalls:1},'unknown input tab selection is ignored');
  api.setDrag({});
  api.selectInput(0);
  assert.equal(api.state().updateCalls,1,'drag blocks input tab switching like track selection');
  api.setDrag(null);
  api.select(3);
  assert.deepEqual({track:api.state().track,inputId:api.state().inputId,updateCalls:api.state().updateCalls},{track:3,inputId:null,updateCalls:2},
   'selecting a loop tab leaves input scope and restores the loop track');
  assert.deepEqual(JSON.parse(JSON.stringify(rpcCalls)),[{operation:'midiConfig',action:'eqTrack',track:3}],
   'loop tab selection keeps the existing native eqTrack routing request');
  assert.equal(panel.style.display,'none','track scope hides the input FX panel');
  assert.equal(moduleElement.style.display,'','track scope shows the track effect modules');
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
 {
  // Shared regular Reverb panel under an explicit input placement adapter:
  // same interactive controls/presets, prefixed stable IDs, target isolation,
  // input focus ownership, rejection fencing and generation refresh.
  const handlers={};
  const create=tag=>{
   const el={tagName:String(tag).toUpperCase(),children:[],style:{},dataset:{},listeners:{},id:'',className:'',textContent:'',value:'',checked:false,disabled:false,title:'',type:'',htmlFor:'',min:'',max:'',step:'',
    get firstChild(){return el.children[0]||null;},
    append(...nodes){for(const node of nodes){node.parentNode=el;el.children.push(node);}},
    appendChild(node){el.append(node);return node;},
    removeChild(node){const index=el.children.indexOf(node);if(index>=0)el.children.splice(index,1);return node;},
    addEventListener(type,fn){(el.listeners[type]??=[]).push(fn);},
    setAttribute(name,value){el[name]=String(value);},
    getAttribute(name){return el[name]??null;},
    scrollIntoView(){},
    getBoundingClientRect(){return {height:0,width:0};}
   };
   return el;
  };
  const doc={activeElement:null,createElement:create,createTextNode:text=>({nodeType:3,textContent:String(text)}),getElementById:()=>null,querySelector:()=>null};
  const win={addEventListener(type,fn){(handlers[type]??=[]).push(fn);}};
  win.AionMidiSliderEdit=class{constructor(element){this.element=element;}update(value,bound){if(!this.element.held&&(bound||doc.activeElement!==this.element))this.element.value=value;}};
  const scope={window:win,document:doc,console,Promise};
  vm.createContext(scope);
  vm.runInContext(equalizer,scope);
  vm.runInContext(fs.readFileSync(path.join(root,'resources/native/reverb.js'),'utf8'),scope);
  const mount=create('div');
  let snapshot={generation:5,mixer:{inputs:[{fxSlots:[{slot:1,backend:'native:reverb',enabled:true,preset:'hall',parameters:{volume:1.1,mix:.4,duration:2.5,decay:1.9,damp:6500,predelay:.04}}]}]}};
  const calls=[],edits=[];let reply=async()=>({ok:true});
  const target={
   kind:'input',key:'reverb',inputId:0,slot:1,document:doc,id:name=>`native-input-0-fx-1-${name}`,mount,capabilities:{machineEngine:false,presets:true},
   label:()=>`Input 0 · FX 2 — CONV. REVERB (B)`,
   identity:s=>`${s.generation}:0:1:native:reverb`,
   state:s=>{const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===1&&item.backend==='native:reverb');return fx?{enabled:fx.enabled,preset:fx.preset||'',engine:'convolution',values:{...fx.parameters}}:null;},
   ready:()=>true,
   dispatch:(action,data,key)=>{calls.push({action,data,key});return reply(action,data,key);},
   midiBound:()=>false,
   syncField:(element,changed,force)=>changed||force||doc.activeElement!==element,
   onEdit:()=>edits.push('edit')
  };
  const panel=scope.window.AionCreateEffectPanel({key:'reverb',target,current:()=>snapshot,notify(){}});
  assert.equal(panel.module.id,'native-input-0-fx-1-native-reverb-panel','input placement panel keeps prefixed unique ID');
  assert.equal(panel.module.dataset.fxScope,'input');assert.equal(panel.module.dataset.inputId,'0');assert.equal(panel.module.dataset.inputSlot,'1');assert.equal(panel.module.dataset.effectKey,'reverb');
  const nodes=[];const walk=node=>{if(node.id)nodes.push(node);for(const child of node.children||[])walk(child);};walk(panel.module);
  const byId=name=>nodes.find(node=>node.id===`native-input-0-fx-1-${name}`);
  const title=byId('native-reverb-title'),preset=byId('sel_reverb'),engine=byId('sel_reverb_engine'),enabled=byId('native-reverb-enabled'),volume=byId('reverbVolume'),mix=byId('reverbMix');
  assert(title&&preset&&engine&&enabled&&volume&&mix,'regular Reverb controls are reused under input placement IDs');
  panel.update();
  assert.equal(title.textContent,'Input 0 · FX 2 — CONV. REVERB (B)');
  assert.equal(engine.value,'convolution');assert.equal(engine.disabled,true,'input Reverb exposes the fixed convolution engine');
  assert.deepEqual(preset.children.slice(1).map(option=>option.textContent),['small','studio','medium','large','hall','plate','bright-plate','spring','cathedral','washed-out','tight-drum','ambient-cloud','dark-cave','dub-space','vocal-room','garage','shimmer-hall'],'regular convolution preset catalog is reused');
  assert.equal(preset.value,'hall');assert.equal(enabled.checked,true);
  assert.equal(Number(volume.value),1.1);assert.equal(byId('reverbVolumeVal').textContent,'1.10');
  assert.equal(Number(mix.value),.4);assert.equal(Number(byId('reverbDamp').value),6500);
  const fire=(element,type,event={})=>{for(const fn of element.listeners[type]||[])fn({stopPropagation(){},...event});};
  const settle=async()=>{for(let n=0;n<8;++n)await Promise.resolve();};
  doc.activeElement=volume;
  snapshot={generation:5,mixer:{inputs:[{fxSlots:[{slot:1,backend:'native:reverb',enabled:true,preset:'hall',parameters:{volume:.7,mix:.6,duration:2.5,decay:1.9,damp:6500,predelay:.04}}]}]}};
  panel.update();
  assert.equal(Number(volume.value),1.1,'focused input regular slider keeps local value while polling');
  assert.equal(Number(mix.value),.6,'other regular controls refresh from the input placement');
  volume.value='.95';fire(volume,'input');
  assert(edits.length>0,'regular input edits clear the full-preset selection');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{action:'set',data:{parameter:'volume',value:.95},key:'reverb:volume'});
  doc.activeElement=preset;reply=async()=>({ok:false,error:'Mixer queue is full'});
  preset.value='cathedral';fire(preset,'change');await settle();
  assert.equal(preset.value,'hall','rejected input preset restores native selection even while focused');
  assert.equal(doc.activeElement,preset,'rejected input preset keeps focus');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),
   {action:'preset',data:{preset:'cathedral',engine:'convolution'}},'regular Reverb preset edit targets the input placement adapter');
  reply=async()=>({ok:true});
  preset.value='plate';fire(preset,'change');await settle();
  assert.equal(preset.value,'plate','successful input preset keeps its focused selection');
  snapshot={generation:6,mixer:{inputs:[{fxSlots:[{slot:1,backend:'native:reverb',enabled:false,preset:'studio',parameters:{volume:.8,mix:.3,duration:1.8,decay:1.5,damp:5000,predelay:.02}}]}]}};
  panel.update();
  assert.equal(preset.value,'studio','generation change refreshes focused preset');
  assert.equal(enabled.checked,false);assert.equal(Number(volume.value),.8);
  const reset=byId('native-reverb-reset');fire(reset,'click');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{action:'reset',data:{}});
  console.log('PASS: shared regular Reverb panel under an explicit input placement target reuses controls/presets, isolates IDs and dispatches, preserves input focus and fences rejected presets');
 }
 {
  // Shared regular EQ panel under an explicit input placement target uses the
  // natively stored preset name across refresh/reload, clears on manual edits,
  // restores rejected selections and isolates duplicate placements.
  const handlers={};
  const makeCanvasContext=()=>({clearRect(){},beginPath(){},moveTo(){},lineTo(){},stroke(){},fillText(){},arc(){},fill(){},strokeRect(){},strokeStyle:'',fillStyle:'',lineWidth:1});
  const create=tag=>{
   const el={tagName:String(tag).toUpperCase(),children:[],style:{},dataset:{},listeners:{},id:'',className:'',textContent:'',value:'',checked:false,disabled:false,title:'',type:'',htmlFor:'',min:'',max:'',step:'',width:0,height:0,innerHTML:'',
    append(...nodes){for(const node of nodes){node.parentNode=el;el.children.push(node);}},
    appendChild(node){el.append(node);return node;},
    add(option){el.appendChild(option);},
    before(){},
    removeChild(node){const index=el.children.indexOf(node);if(index>=0)el.children.splice(index,1);node.parentNode=null;return node;},
    addEventListener(type,fn){(el.listeners[type]??=[]).push(fn);},
    setAttribute(name,value){el[name]=String(value);},
    getAttribute(name){return el[name]??null;},
    focus(){doc.activeElement=el;},
    blur(){if(doc.activeElement===el)doc.activeElement=null;},
    click(){for(const fn of el.listeners.click||[])fn({type:'click',target:el,preventDefault(){},stopPropagation(){}});},
    scrollIntoView(){},
    getBoundingClientRect(){return {left:0,top:0,width:600,height:180};}
   };
   const lower=String(tag).toLowerCase();
   if(lower==='canvas'){el.width=600;el.height=240;el.getContext=()=>makeCanvasContext();}
   if(lower==='div'){
    const cache=new Map();el.__ids=cache;
    const search=(node,target)=>{if(node.id===target)return node;for(const child of node.children||[]){const found=search(child,target);if(found)return found;}return null;};
    el.querySelector=selector=>{
     if(!selector.startsWith('#'))return null;
     const name=selector.slice(1);
     if(cache.has(name))return cache.get(name);
     for(const cached of cache.values()){const found=search(cached,name);if(found)return found;}
     let guess='div';
     if(name.endsWith('-eqCanvas'))guess='canvas';
     else if(name.endsWith('-sel_eq'))guess='select';
     else if(name.endsWith('-native-eq-enabled'))guess='input';
     else if(name.endsWith('-native-eq-reset'))guess='button';
     else if(name.endsWith('-native-eq-point'))guess='div';
     else if(name.endsWith('-native-eq-title'))guess='span';
     else if(name.endsWith('-native-eq-controls'))guess='div';
     else return null;
     const child=create(guess);child.id=name;cache.set(name,child);
     return child;
    };
   }
   return el;
  };
  const doc={activeElement:null,createElement:create,getElementById:()=>null,querySelector:()=>null};
  const win={addEventListener(type,fn){(handlers[type]??=[]).push(fn);}};
  win.AionMidiSliderEdit=class{constructor(element){this.element=element;}update(value,bound){if(!this.element.held&&(bound||doc.activeElement!==this.element))this.element.value=value;}};
  const scope={window:win,document:doc,Option:function(text,value){return {textContent:String(text),value:String(value)};},console,Promise};
  vm.createContext(scope);vm.runInContext(equalizer,scope);
  const flat={lcFreq:20,lsFreq:100,lsGain:0,p1Freq:1000,p1Gain:0,p1Q:.707,p2Freq:500,p2Gain:0,p2Q:.707,p3Freq:1000,p3Gain:0,p3Q:.707,p4Freq:2000,p4Gain:0,p4Q:.707,p5Freq:4000,p5Gain:0,p5Q:.707,p6Freq:8000,p6Gain:0,p6Q:.707,hsFreq:5000,hsGain:0,hcFreq:20000};
  const drums={...flat,lcFreq:30,lsFreq:80,lsGain:3,p1Freq:400,p1Gain:-4,p1Q:1,hsFreq:8000,hsGain:3,hcFreq:18000};
  const bass={...flat,lcFreq:30,lsFreq:80,lsGain:4,p1Freq:300,p1Gain:-3,p1Q:1,hsFreq:2000,hsGain:0,hcFreq:5000};
  const guitar={...flat,lcFreq:80,lsFreq:150,lsGain:0,p1Freq:2500,p1Gain:3,p1Q:.7,hsFreq:6000,hsGain:0,hcFreq:12000};
  const makeSnapshot=(p0,v0,p1,v1)=>({generation:7,mixer:{inputs:[{fxSlots:[
   {slot:0,backend:'native:eq',enabled:true,preset:p0,parameters:{...v0}},
   {slot:1,backend:'native:eq',enabled:true,preset:p1,parameters:{...v1}}
  ]}]}});
  let snapshot=makeSnapshot('Drums',drums,'Bass',bass);
  const calls=[];let reply=async()=>({ok:true});
  const makePanel=slot=>{
   const target={
    kind:'input',key:'eq',inputId:0,slot,document:doc,id:name=>`native-input-0-fx-${slot}-${name}`,mount:create('div'),capabilities:{presets:true},
    label:()=>`Input 0 · FX ${slot+1} — EQ (10-Band) (Q)`,
    identity:s=>`${s.generation}:0:${slot}:native:eq`,
    state:s=>{const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===slot&&item.backend==='native:eq');return fx?{enabled:fx.enabled,preset:fx.preset||'',values:{...fx.parameters}}:null;},
    ready:()=>true,
    dispatch:(action,data,key)=>{calls.push({slot,action,data,key});return reply(action,data,key);},
    midiBound:()=>false,onEdit:()=>{}
   };
   const panel=scope.window.AionEqualizerPanel({target,rpc:async()=>({ok:true}),current:()=>snapshot,notify(){}});
   return {panel,preset:panel.module.querySelector(`#native-input-0-fx-${slot}-sel_eq`),gain:panel.module.querySelector(`#native-input-0-fx-${slot}-eqP1Gain`)};
  };
  const fire=(element,type)=>{for(const fn of element.listeners[type]||[])fn({type,target:element,stopPropagation(){}});};
  const settle=async()=>{for(let n=0;n<10;++n)await Promise.resolve();};
  const first=makePanel(0),second=makePanel(1);
  first.panel.update();second.panel.update();
  assert.equal(first.preset.value,'Drums','input EQ panel displays the natively stored preset name');
  assert.equal(second.preset.value,'Bass','duplicate input EQ placement displays its own stored preset');
  const reload=makePanel(0);reload.panel.update();
  assert.equal(reload.preset.value,'Drums','reloaded input EQ panel restores the stored preset without local state');
  // Apply a preset on the second duplicate; only that placement changes.
  doc.activeElement=second.preset;
  second.preset.value='Guitar';fire(second.preset,'change');await settle();
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{slot:1,action:'preset',data:{preset:'Guitar'}},'input EQ preset targets its own placement');
  assert.equal(second.preset.value,'Guitar','successful input EQ preset keeps focused selection');
  snapshot=makeSnapshot('Drums',drums,'Guitar',guitar);first.panel.update();second.panel.update();
  assert.equal(first.preset.value,'Drums');assert.equal(second.preset.value,'Guitar');
  // Manual range edit clears the stored selection immediately and remains
  // custom after the authoritative snapshot arrives.
  doc.activeElement=first.gain;
  first.gain.value='5';fire(first.gain,'input');
  assert.equal(calls.at(-1).slot,0);assert.equal(calls.at(-1).action,'set');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1).data)),{values:{p1Gain:5}});
  first.panel.update();assert.equal(first.preset.value,'','manual input EQ edit clears the displayed preset');
  snapshot=makeSnapshot('',{...drums,p1Gain:5},'Guitar',guitar);first.panel.update();second.panel.update();
  assert.equal(first.preset.value,'','authoritative custom state keeps manual clearing');
  assert.equal(second.preset.value,'Guitar','manual edit cannot clear the duplicate placement preset');
  // Rejected preset restores the stored native selection even while focused.
  snapshot=makeSnapshot('Vocal Presence',{...flat,lcFreq:100,lsFreq:200,lsGain:-2,p1Freq:3000,p1Gain:3,p1Q:.7,hsFreq:10000,hsGain:2,hcFreq:20000},'Guitar',guitar);
  first.panel.update();
  assert.equal(first.preset.value,'Vocal Presence');
  doc.activeElement=first.preset;
  reply=async()=>({ok:false,error:'Mixer queue is full'});
  first.preset.value='Drums';fire(first.preset,'change');await settle();
  assert.equal(first.preset.value,'Vocal Presence','rejected input EQ preset restores native selection even while focused');
  assert.equal(doc.activeElement,first.preset,'rejected input EQ preset keeps focus');
  assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))),{slot:0,action:'preset',data:{preset:'Drums'}});
  reply=async()=>({ok:true});
  doc.activeElement=null;
  first.preset.value='Telephone';fire(first.preset,'change');await settle();
  snapshot=makeSnapshot('Telephone',{...flat,lcFreq:400,lsFreq:500,lsGain:-6,p1Freq:2000,p1Gain:4,p1Q:1.5,hsFreq:3000,hsGain:-8,hcFreq:4000},'Guitar',guitar);
  first.panel.update();second.panel.update();
  assert.equal(first.preset.value,'Telephone','accepted input EQ preset follows the stored snapshot');
  assert.equal(second.preset.value,'Guitar','accepted input EQ preset leaves the duplicate placement unchanged');
  console.log('PASS: shared regular EQ panel uses the stored input preset across refresh/reload, clears on manual edits, restores rejected selections and isolates duplicate placements');
 }
})().catch(error=>{console.error(error);process.exitCode=1;});

// Native INPUT FX preset library UI: production bridge request shapes, focused
// ownership, stable IDs and rejection fencing.
(async()=>{
  const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
  {
   const begin=source.indexOf('        // INPUT_FX_PRESET_UI_BEGIN');
   const end=source.indexOf('        // INPUT_FX_PRESET_UI_END',begin);
   assert(begin>=0&&end>begin,'locate production input FX preset UI');
   const block=source.slice(source.indexOf('\n',begin)+1,end);
   const makeNode=()=>({value:'',textContent:'',disabled:false,children:[],get options(){const out=[];for(const child of this.children){if(child&&Array.isArray(child.children)&&child.children.length)out.push(...child.children);else out.push(child);}return out;},appendChild(child){this.children.push(child);},replaceChildren(){this.children=[];}});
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
   assert(source.includes('id="native-input-fx-preset"')&&source.includes('aria-label="Load Complete Input FX Preset"'),'preset selector markup');
   assert(source.includes('id="native-input-fx-preset-rename"')&&source.includes('>RENAME PRESET</button>'),'preset rename control markup');
   assert(source.includes('id="native-input-fx-preset-duplicate"')&&source.includes('>DUPLICATE PRESET</button>'),'preset duplicate control markup');
   assert(source.includes('id="native-input-fx-preset-move-up"')&&source.includes('>MOVE UP</button>'),'preset move up control markup');
   assert(source.includes('id="native-input-fx-preset-move-down"')&&source.includes('>MOVE DOWN</button>'),'preset move down control markup');
   assert(source.includes("syncInputFxPresetOptions(snapshot.mixer?.presets,active)"),'refresh synchronizes the input FX preset library');
   context.syncInputFxPresetOptions([{id:2,name:'<b>Lead</b>'},{id:5,name:'Bass'}],true);
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','FULL PRESET'],['2','[FULL] <b>Lead</b>'],['5','[FULL] Bass']],
    'full preset options use stable IDs, FULL label and plain-text names');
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
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','FULL PRESET'],['2','[FULL] <b>Lead</b>'],['5','[FULL] Bass 2']],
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
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','FULL PRESET'],['2','[FULL] Lead Renamed Ñ'],['5','[FULL] Bass']],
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
   assert.deepEqual(select.children.map(o=>[o.value,o.textContent]),[['','FULL PRESET'],['2','[FULL] Lead Renamed Ñ'],['6','[FULL] Lead Copy Ñ'],['5','[FULL] Bass']],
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
})().catch(error=>{console.error(error);process.exitCode=1;});

// Native drone rack presentation model: the preserved reference note math,
// bounded values and complete scale list stay testable without a DOM.
{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const begin=source.indexOf('// DRONE_UI_MODEL_BEGIN'), end=source.indexOf('// DRONE_UI_MODEL_END',begin);
 assert(begin>=0&&end>begin,'locate the production drone UI model');
 const scope={};
 vm.runInNewContext(source.slice(begin,end)+'\nglobalThis.createDroneUiModel=createDroneUiModel;',scope);
 const model=scope.createDroneUiModel();
 assert.equal(model.noteName(0),'C2');
 assert.equal(model.noteName(12),'C3');
 assert.equal(model.noteName(0.5),'C#2-50c','fractional offsets stay microtonal with cents');
 assert.equal(model.stepPitch(0.5),0);
 assert.equal(model.stepPitch(0.75),6);
 assert.equal(model.stepPitch(2),12,'pitch clamps to the stored 0..1 range');
 assert.equal(model.clamp(NaN,0,1),0,'non-finite input falls back to the minimum');
 assert.equal(model.scaleNames.length,38,'all preserved reference scales remain selectable');
 const drag={startPitch:0.5,startVelocity:0.5,width:100,height:100,axis:null};
 assert.equal(model.dragValue(drag,2,3),null,'dead zone keeps a click a gate toggle');
 const pitch=model.dragValue(drag,0,-20);assert.equal(pitch.field,'pitch');assert(Math.abs(pitch.value-0.7)<1e-9);
 const locked=model.dragValue(drag,20,0);assert.equal(locked.field,'pitch');assert(Math.abs(locked.value-0.5)<1e-9,'axis locks after the first move');
 const chain={equalizer:{enabled:true},compressor:{enabled:false},dusk:{enabled:false},zigZ:{enabled:false},griz:{enabled:false},drives:[{enabled:true},{enabled:false},{enabled:false}]};
 const plain=request=>JSON.parse(JSON.stringify(request));
 const order='QCATFODBVKZG';
 assert.deepEqual(plain(model.fxToggle('Q',chain,order)),{action:'chainSet',effect:'equalizer',enabled:false,order});
 assert.deepEqual(plain(model.fxToggle('C',chain,order)),{action:'chainSet',effect:'compressor',enabled:true,order});
 assert.deepEqual(plain(model.fxToggle('T',chain,order)),{action:'chainSet',effect:'drive',enabled:false,index:0,order});
 assert.deepEqual(plain(model.fxToggle('O',chain,order)),{action:'chainSet',effect:'drive',enabled:true,index:1,order});
 assert.deepEqual(plain(model.fxToggle('F',chain,order)),{action:'chainSet',effect:'drive',enabled:true,index:2,order});
 assert.equal(model.fxEnabled('K',chain),false,'K is the native Dusk routing letter');
 assert.equal(model.fxEnabled('D',chain),false,'D is Delay metadata, not Dusk');
 assert.equal(model.fxToggle('K',chain,order).effect,'dusk');
 assert.equal(model.fxToggle('D',chain,order).effect,'delay','native D uses the regular Delay target');
 assert.equal(model.fxToggle('V',chain,order),null,'unsupported letters never produce a request');
 const routed=model.fxToggle('Z',chain,'QC');
 assert.equal(routed.order,'QCZ','enabling appends a missing routing letter');
 assert.equal(model.fxToggle('Z',chain,'').order,'Z','an empty chain adds only the explicitly requested effect');
 assert.deepEqual(plain(model.copyRequest(3,1)),{action:'copy',id:3,target:1},'GET copies the chosen source into this drone');
 assert.deepEqual(plain(model.stateInfo('playing')),{state:'playing',label:'PLAYING',color:'#0f0'});
 assert.deepEqual(plain(model.stateInfo('armed')),{state:'armed',label:'ARMED',color:'#ff0'});
 assert.deepEqual(plain(model.stateInfo('stopping')),{state:'stopping',label:'STOPPING',color:'#ffaa00'});
 assert.deepEqual(plain(model.stateInfo('stopped')),{state:'stopped',label:'STOPPED',color:'#0ff'});
 assert.deepEqual(plain(model.stateInfo('bogus')),{state:'stopped',label:'STOPPED',color:'#0ff'},'unknown stages fall back to stopped');
 assert.deepEqual(Array.from(model.modelNames),['Analog','Kick','Snare','Metal','Texture','Natural'],'single model dropdown lists the six native models in owner order');
 assert.equal(model.normalizeModel('kick'),1);assert.equal(model.normalizeModel('metallic'),3);assert.equal(model.normalizeModel(4),4);
 assert.equal(model.normalizeModel('natural'),5);assert.equal(model.normalizeModel('skin'),5);assert.equal(model.normalizeModel('wood'),5);
 assert.equal(model.normalizeModel('unknown'),0);assert.equal(model.normalizeModel(-1),0);
 const analogKeys=Array.from(model.modelPanelKeys(0));
 for(const key of ['osc1Type','osc2Type','subType','cutoff','res','envMod','attack','decay','sustain','release','lfoRate','lfoDepth','noiseType','noiseMix','drive'])
  assert(analogKeys.includes(key),'Analog panel retains '+key);
 const kickKeys=Array.from(model.modelPanelKeys(1));
 for(const key of ['strike','pitchAmount','pitchDecay','ampDecay','tone','brightness','variation','volume','pan','drive'])
  assert(kickKeys.includes(key),'Kick panel exposes '+key);
 for(const key of ['cutoff','res','lfoRate','noiseType','textureMorph','attack'])
  assert(!kickKeys.includes(key),'Kick panel hides inapplicable '+key);
 const snareKeys=Array.from(model.modelPanelKeys(2));
 assert(snareKeys.includes('modal')&&snareKeys.includes('noiseMix')&&snareKeys.includes('noiseType'),'Snare exposes body/noise controls');
 assert(!snareKeys.includes('textureMorph')&&!snareKeys.includes('cutoff'),'Snare hides inapplicable controls');
 const metalKeys=Array.from(model.modelPanelKeys(3));
 assert(metalKeys.includes('strike')&&metalKeys.includes('modal')&&metalKeys.includes('ampDecay'),'Metal exposes strike/body/decay');
 assert(!metalKeys.includes('noiseType')&&!metalKeys.includes('noiseMix')&&!metalKeys.includes('cutoff'),'Metal hides inapplicable noise/filter controls');
 const textureKeys=Array.from(model.modelPanelKeys(4));
 for(const key of ['textureMorph','textureMotion','textureGrain','tone','attack','decay','sustain','release'])
  assert(textureKeys.includes(key),'Texture panel exposes '+key);
 assert(!textureKeys.includes('cutoff')&&!textureKeys.includes('noiseType')&&!textureKeys.includes('strike'),'Texture hides inapplicable controls');
 const naturalKeys=Array.from(model.modelPanelKeys(5));
 for(const key of ['strike','pitchAmount','pitchDecay','ampDecay','modal','noiseType','noiseMix','tone','brightness','variation','volume','pan','drive'])
  assert(naturalKeys.includes(key),'Natural panel exposes existing control '+key);
 assert(!naturalKeys.includes('cutoff')&&!naturalKeys.includes('lfoRate')&&!naturalKeys.includes('textureMorph')&&!naturalKeys.includes('attack'),'Natural hides inapplicable controls');
 for(const [id,keys] of [[0,['cutoff','res','drive']],[1,['strike','pitchAmount','ampDecay']],[2,['strike','tone','ampDecay']],[3,['strike','modal','ampDecay']],[4,['textureMorph','textureMotion','textureGrain']],[5,['strike','tone','modal']]]){
  const live=model.liveControls(id);
  assert.equal(live.length,3,'LIVE exposes exactly three relevant model controls for '+model.modelNames[id]);
  assert.deepEqual(Array.from(live.map(control=>control.key)),keys,'LIVE controls match '+model.modelNames[id]);
  assert(live.every(control=>model.modelPanelKeys(id).includes(control.key)),'LIVE controls reuse real panel parameters for '+model.modelNames[id]);
 }
 console.log('PASS: native drone rack keeps reference note math, bounded values, native FX letters, copy direction, transport palette and model-specific controls');
}

// Native tracker UI wiring: the preserved controls/canvas are activated and
// bound by the self-contained native controller; edits, transport, polling and
// original .trk save/load reach the shared native state even though the page
// CSP prevents the original tracker module from executing.
(async()=>{
 const html=fs.readFileSync(path.join(root,'resources/ui/index.html'),'utf8');
 for(const needle of ['id="trackerPlayBtn"','id="trackerStopBtn"','class="tracker-transport-actions"','class="tracker-pattern-actions"','id="loadSongFile"','id="trackerSongModeBtn"','id="trackerPatternModeBtn"','id="patternSelect"','id="trackerSequenceInput"','id="trackerAddRowBtn"','id="trackerFollow"'])
  assert(html.includes(needle),'reference tracker markup keeps '+needle);
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const begin=source.indexOf('// TRACKER_UI_BEGIN'),end=source.indexOf('// TRACKER_UI_END',begin);
 assert(begin>=0&&end>begin,'locate production tracker UI wiring');
 const factory=source.slice(source.indexOf('\n',begin)+1,end);
 const lib={};
 vm.runInNewContext(factory+'\nglobalThis.createTrackerUi=createTrackerUi;',lib);
 assert.equal(typeof lib.createTrackerUi,'function','production native tracker factory loads without original page scripts');
 const drawn=[];
 const makeElement=(id='')=>{const listeners={};const el={id,disabled:true,title:'Unavailable in this preview',value:'',checked:true,textContent:'',width:0,height:0,style:{},dataset:{},children:[],attrs:{},listeners,
  classList:{toggle(){},add(){},remove(){}},
  addEventListener(type,fn){(listeners[type]??=[]).push(fn);},
  emit(type,event={}){for(const fn of listeners[type]||[])fn(event);},
  setAttribute(name,value){this.attrs[name]=String(value);},
  getAttribute(name){return this.attrs[name]??null;},
  removeAttribute(name){if(name==='title')delete this.title;delete this.attrs[name];},
  replaceChildren(...nodes){this.children=nodes;},
  appendChild(node){this.children.push(node);return node;},
  click(){this.clicked=(this.clicked||0)+1;}};return el;};
 const dom=Object.fromEntries(['trackerPlayBtn','trackerStopBtn','trackerSongModeBtn','trackerPatternModeBtn','patternSelect','trackerSequenceInput','trackerAddRowBtn','trackerFollow','loadSongFile','trackerRunState','trackerModeState','trackerPatternInfo','trackerCanvas'].map(id=>[id,makeElement(id)]));
 dom.trackerFollow.checked=true;dom.loadSongFile.value='';dom.loadSongFile.files=[];
 dom.trackerRunState.dataset={};const runStrong=makeElement('run-strong');dom.trackerRunState.querySelector=selector=>selector==='strong'?runStrong:null;
 const transportButtons=[dom.trackerPlayBtn,dom.trackerStopBtn,makeElement('saveSong'),makeElement('loadSong')];
 const patternButtons=[makeElement('addPattern'),makeElement('clonePattern'),makeElement('deletePattern')];
 const ctx={fillStyle:'',strokeStyle:'',font:'',textAlign:'',
  resetTransform(){},setTransform(){},scale(){},fillRect(){},beginPath(){},moveTo(){},lineTo(){},stroke(){},
  fillText(text,x,y){drawn.push({text:String(text),x,y});}};
 dom.trackerCanvas.width=0;dom.trackerCanvas.height=0;
 dom.trackerCanvas.getContext=()=>ctx;
 dom.trackerCanvas.getBoundingClientRect=()=>({left:10,top:20,width:670,height:276});
 let createdOptions=0;
 const document={activeElement:null,
  getElementById:id=>dom[id]??null,
  querySelectorAll:selector=>selector==='.tracker-transport-actions button'?transportButtons:selector==='.tracker-pattern-actions button'?patternButtons:[],
  createElement:tag=>{if(tag==='option')++createdOptions;return makeElement(tag);}};
 // Fake native tracker state and RPC bridge.
 const nativeState={patterns:[{rows:2,data:{'0_0':'MUT'}},{rows:1,data:{'0_1':'ON'}}],playlist:[0,1],mode:'pattern',selected:1,revision:5,playing:false,row:0,playlistIndex:0};
 const status=()=>({revision:nativeState.revision,patternCount:nativeState.patterns.length,playlistLength:nativeState.playlist.length,selectedPattern:nativeState.selected,mode:nativeState.mode,playing:nativeState.playing,row:nativeState.row,playlistIndex:nativeState.playlistIndex,pattern:nativeState.selected});
 const codes={N:'ON',F:'OFF',M:'MUT',U:'UNM',L:'LOP'};
 const decode=request=>{const data={},rows=Number(request.rows),text=String(request.data||'');for(let row=0;row<rows;++row)for(let col=0;col<20;++col){const ch=text[row*20+col];if(ch&&ch!=='.'&&codes[ch])data[`${row}_${col}`]=codes[ch];}return{rows,data};};
 const calls=[];
 let lastPlayReply=null;
 const rpc=async request=>{
  calls.push(JSON.parse(JSON.stringify(request)));
  if(request.operation!=='tracker')return {ok:true};
  const action=request.action;
  if(action==='get'||action==='save')return {ok:true,song:{version:1,type:'ascii_tracker_song',loopColumns:20,droneColumns:0,playlist:nativeState.playlist.slice(),patterns:nativeState.patterns.map(p=>({rows:p.rows,data:{...p.data}}))},tracker:status()};
  if(action==='status')return {ok:true,tracker:status()};
  if(action==='setPattern'){nativeState.patterns[request.index]=decode(request);nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='deletePattern'){nativeState.patterns.splice(request.index,1);nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='setPlaylist'){nativeState.playlist=Array.isArray(request.playlist)?request.playlist.slice():[0];nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='setMode'){nativeState.mode=request.mode==='pattern'?'pattern':'song';nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='selectPattern'){nativeState.selected=Number(request.index)||0;nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='setCell'){const p=nativeState.patterns[request.pattern];if(p){if(request.command==='---')delete p.data[`${request.row}_${request.column}`];else p.data[`${request.row}_${request.column}`]=request.command;}nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='play'){
   if(request.row!==undefined)nativeState.row=Number(request.row)||0;
   if(request.playlistIndex!==undefined)nativeState.playlistIndex=Number(request.playlistIndex)||0;
   if(request.pattern!==undefined)nativeState.selected=Number(request.pattern)||0;
   if(request.mode!==undefined)nativeState.mode=request.mode==='pattern'?'pattern':'song';
   nativeState.playing=true;nativeState.revision++;
   lastPlayReply={ok:true,started:true,tracker:status()};return lastPlayReply;
  }
  if(action==='pause'||action==='stop'){nativeState.playing=false;if(action==='stop'){nativeState.row=0;nativeState.playlistIndex=0;}nativeState.revision++;return {ok:true,tracker:status()};}
  if(action==='load'){
   const song=request.song;
   if(!song||typeof song!=='object'||Array.isArray(song)||!Array.isArray(song.patterns)||!song.patterns.length)
    return {ok:false,error:'Invalid song patterns'};
   const patterns=[];
   for(const pattern of song.patterns){
    if(!pattern||!Number.isInteger(pattern.rows)||pattern.rows<1||!pattern.data||typeof pattern.data!=='object'||Array.isArray(pattern.data))
     return {ok:false,error:'Invalid song pattern data'};
    const data={};
    for(const [key,command] of Object.entries(pattern.data)){
     if(!/^(0|[1-9]\d*)_(0|[1-9]\d*)$/.test(key)||!['---','ON','OFF','MUT','UNM','LOP'].includes(command))
      return {ok:false,error:'Invalid song pattern cell'};
     const [row]=key.split('_').map(Number);
     if(row<0||row>=pattern.rows)return {ok:false,error:'Invalid song pattern cell'};
     // Deliberately retain an unsupported column in the reply: the GUI's
     // working/saved state must still prune columns >= 20.
     data[key]=command;
    }
    patterns.push({rows:pattern.rows,data});
   }
   nativeState.patterns=patterns;
   nativeState.playlist=Array.isArray(song.playlist)&&song.playlist.length?song.playlist.slice():[0];
   if(song.mode==='pattern'||song.mode==='song')nativeState.mode=song.mode;
   nativeState.selected=0;nativeState.row=0;nativeState.playlistIndex=0;nativeState.playing=false;nativeState.revision++;
   return {ok:true,song:{version:1,type:'ascii_tracker_song',loopColumns:20,droneColumns:0,playlist:nativeState.playlist.slice(),patterns:nativeState.patterns.map(p=>({rows:p.rows,data:{...p.data}}))},tracker:status()};
  }
  return {ok:true,tracker:status()};
 };
 const notices=[];
 const savedBlobs=[];
 const env={rpc,notify:message=>notices.push(String(message)),document,getSnapshot:()=>({audioReady:true,generation:7,syncBpm:120,syncNum:4,syncDen:4}),
  window:{devicePixelRatio:1,alert:message=>notices.push('alert:'+message),
   Blob:function(parts){this.text=String(parts.join(''));savedBlobs.push(this.text);},
   URL:{createObjectURL:()=> 'blob:tracker-song',revokeObjectURL:()=>{}},setTimeout:fn=>0}};
 const ui=lib.createTrackerUi(env);
 assert(ui&&typeof ui.applyStatus==='function','factory returns status receiver');
 for(const el of [dom.trackerPlayBtn,dom.trackerStopBtn,dom.trackerSongModeBtn,dom.trackerPatternModeBtn,dom.patternSelect,dom.trackerSequenceInput,dom.trackerAddRowBtn,dom.trackerFollow,dom.loadSongFile,...transportButtons,...patternButtons]){assert.equal(el.disabled,false,'tracker control enabled: '+el.id);assert(!el.title&&!el.attrs.title,'preview disable tooltip removed');}
 const flush=async(n=600)=>{for(let i=0;i<n;++i)await Promise.resolve();};
 await flush();
 assert.deepEqual(dom.patternSelect.children.map(option=>[option.value,option.textContent]),[['0','00'],['1','01']],'native patterns populate preserved selector');
 assert.equal(dom.patternSelect.value,'1');
 assert.equal(dom.trackerPatternInfo.textContent,'PAT 01 · 1 ROWS');
 assert.equal(dom.trackerSequenceInput.value,'00, 01');
 assert.equal(dom.trackerPlayBtn.textContent,'[P]LAY PATTERN');
 assert.equal(dom.trackerModeState.textContent,'PATTERN MODE');
 assert.equal(dom.trackerCanvas.width,670,'canvas draws the 20 native loop columns');
 assert.equal(dom.trackerCanvas.height,20+16,'canvas draws the selected pattern rows');
 assert(drawn.some(entry=>entry.text==='20'),'loop column 20 header rendered');
 assert(drawn.some(entry=>entry.text==='ON'),'native cell data rendered on preserved canvas');
 assert(dom.trackerCanvas.style.width==='670px'&&dom.trackerCanvas.style.height==='36px');
 // Real canvas click edits the selected native pattern and ignores unported/header clicks.
 dom.patternSelect.value='0';dom.patternSelect.emit('change');await flush();
 assert(calls.some(call=>call.operation==='tracker'&&call.action==='selectPattern'&&call.index===0),'select control sends pattern choice');
 assert(drawn.some(entry=>entry.text==='MUT'),'selected pattern row redraws native cell data');
 const beforeCell=calls.length;
 dom.trackerCanvas.emit('click',{clientX:10+30+16,clientY:20+20+8});await flush();
 assert.deepEqual(calls.slice(beforeCell).filter(call=>call.operation==='tracker'&&call.action==='setCell').at(-1),
  {operation:'tracker',action:'setCell',pattern:0,row:0,column:0,command:'UNM'});
 const afterCell=calls.length;
 dom.trackerCanvas.emit('click',{clientX:10+30+20*32+5,clientY:20+20+8});await flush();
 dom.trackerCanvas.emit('click',{clientX:10+10,clientY:20+20+8});await flush();
 assert.equal(calls.slice(afterCell).filter(call=>call.operation==='tracker').length,0,'column 20 and row header stay unported/non-editing');
 // Play -> native play; second click pauses only; no loop/drone stopAll.
 dom.trackerPlayBtn.emit('click');await flush();
 const play=calls.filter(call=>call.operation==='tracker'&&call.action==='play').at(-1);
 assert.deepEqual(play,{operation:'tracker',action:'play',mode:'pattern',pattern:0});
 assert.equal(dom.trackerPlayBtn.textContent,'STOP PATTERN');
 assert.equal(runStrong.textContent,'RUNNING PATTERN');
 assert(!calls.some(call=>call.operation==='loop'&&call.action==='stopAll'),'play never touches loop audio directly');
 const beforePause=calls.length;
 dom.trackerPlayBtn.emit('click');await flush();
 assert(calls.slice(beforePause).some(call=>call.operation==='tracker'&&call.action==='pause'),'playing click sends native pause');
 assert(!calls.some(call=>call.operation==='loop'&&call.action==='stopAll'),'pause keeps loop audio running');
 assert(!calls.some(call=>call.operation==='drone'&&call.action==='stopAll'),'pause keeps drones running');
 assert.equal(dom.trackerPlayBtn.textContent,'[P]LAY PATTERN');
 // Poll progress updates row/mode and follow; rapid pause/play omits stale cursor.
 nativeState.row=1;
 ui.applyStatus({...status(),revision:nativeState.revision+1,playing:true,mode:'pattern',pattern:0,row:1,playlistIndex:0});
 assert.equal(dom.trackerPlayBtn.textContent,'STOP PATTERN');assert.equal(runStrong.textContent,'RUNNING PATTERN');
 const beforeRapid=calls.length;
 dom.trackerPlayBtn.emit('click');await flush();
 dom.trackerPlayBtn.emit('click');await flush();
 const rapid=calls.slice(beforeRapid);
 assert(rapid.some(call=>call.operation==='tracker'&&call.action==='pause'),'rapid toggle sends pause first');
 const rapidPlay=rapid.filter(call=>call.operation==='tracker'&&call.action==='play').at(-1);
 assert.deepEqual(rapidPlay,{operation:'tracker',action:'play',mode:'pattern',pattern:0},'rapid play omits stale cursor');
 assert.equal(lastPlayReply.tracker.row,1,'native retained pause cursor resumes at the next row');
 // Explicit STOP resets tracker position and stops loops/drones.
 const beforeStop=calls.length;
 dom.trackerStopBtn.emit('click');await flush();
 const stopCalls=calls.slice(beforeStop);
 assert(stopCalls.some(call=>call.operation==='tracker'&&call.action==='stop'),'STOP sends tracker stop');
 assert(stopCalls.some(call=>call.operation==='loop'&&call.action==='stopAll'&&call.generation===7),'STOP sends native loop stopAll');
 assert(stopCalls.some(call=>call.operation==='drone'&&call.action==='stopAll'),'STOP sends drone stopAll');
 assert.equal(dom.trackerPlayBtn.textContent,'[P]LAY PATTERN');
 // Structural add/clone/delete persist even while stopped.
 const beforeAdd=calls.length;
 patternButtons[0].emit('click');await flush();
 const addCalls=calls.slice(beforeAdd);
 assert(addCalls.some(call=>call.action==='setPattern'&&call.index===2&&call.rows===16),'ADD persists a new pattern');
 assert.equal(dom.patternSelect.children.length,3);
 patternButtons[1].emit('click');await flush();
 assert.equal(dom.patternSelect.children.length,4);assert(calls.some(call=>call.action==='setPattern'&&call.index===3));assert(calls.some(call=>call.action==='setPattern'));
 const beforeDelete=calls.length;
 patternButtons[2].emit('click');await flush();
 assert.equal(dom.patternSelect.children.length,3);
 assert(calls.slice(beforeDelete).some(call=>call.action==='deletePattern'),'delete pattern removes native excess');
 assert(calls.slice(beforeDelete).some(call=>call.action==='setPlaylist'),'delete pattern remaps native playlist');
 // ADD ROW sends the bounded compact payload and updates disabled/label state.
 const beforeRow=calls.length;
 patternButtons[0].emit('click');await flush(); // pattern index 3
 dom.trackerAddRowBtn.emit('click');await flush();
 const rowCall=calls.slice(beforeRow).filter(call=>call.action==='setPattern').at(-1);
 assert.equal(rowCall.index,3);assert.equal(rowCall.rows,17);assert.equal(rowCall.data.length,17*20);
 assert.equal(dom.trackerPatternInfo.textContent,'PAT 03 · 17 ROWS');
 // Sequence editor sanitizes like the original and sends normalized playlist.
 dom.trackerSequenceInput.value='0,a1';dom.trackerSequenceInput.emit('input');
 assert.equal(dom.trackerSequenceInput.value,'0,1');
 const beforeSequence=calls.length;
 dom.trackerSequenceInput.emit('change');await flush();
 assert.deepEqual(calls.slice(beforeSequence).filter(call=>call.action==='setPlaylist').at(-1),
  {operation:'tracker',action:'setPlaylist',playlist:[0,1]});
 // Original .trk LOAD is one validated native import; malformed replies leave state intact.
 const beforeLoad=calls.length;
 dom.loadSongFile.files=[{text:async()=>JSON.stringify({type:'ascii_tracker_song',loopColumns:20,playlist:[0],patterns:[{rows:1,data:{'0_0':'LOP','0_20':'ON'}}]})}];
 dom.loadSongFile.emit('change',{target:dom.loadSongFile});await flush();
 const loadCalls=calls.slice(beforeLoad);
 const loadCall=loadCalls.find(call=>call.operation==='tracker'&&call.action==='load');
 assert(loadCall&&loadCall.song.patterns[0].data['0_0']==='LOP','loaded .trk document reaches one native import action');
 assert(!loadCalls.some(call=>call.action==='setPattern'||call.action==='setPlaylist'||call.action==='setMode'),'load never applies partial sequential edits');
 assert(notices.some(message=>String(message).includes('Song loaded')),'original loaded confirmation retained');
 assert.equal(dom.patternSelect.children.length,1);
 const beforeSave=calls.length;
 transportButtons[2].emit('click');await flush();
 assert(savedBlobs.length>0,'native save builds a .trk JSON blob');
 const exported=JSON.parse(savedBlobs.at(-1));
 assert.equal(exported.loopColumns,20);assert.equal(exported.droneColumns,0);
 assert.equal(exported.patterns[0].data['0_0'],'LOP');
 assert(!('0_20' in exported.patterns[0].data),'working/saved tracker state drops columns >= 20');
 assert.equal(calls.length,beforeSave,'saveSong is local and sends no native mutation');
 const afterLoad=calls.length;
 dom.loadSongFile.files=[{text:async()=>JSON.stringify({type:'ascii_tracker_song',patterns:[{rows:1,data:{'0_x':'LOP'}}]})}];
 dom.loadSongFile.emit('change',{target:dom.loadSongFile});await flush();
 const failedLoads=calls.slice(afterLoad).filter(call=>call.operation==='tracker');
 assert.equal(failedLoads.length,1,'malformed .trk load submits one validation request');
 assert.equal(failedLoads[0].action,'load');
 assert(notices.length>0,'malformed .trk load reports without damaging state');
 assert.equal(dom.patternSelect.children.length,1,'malformed load preserves working patterns');
 assert.equal(dom.trackerPlayBtn.textContent,'[P]LAY PATTERN');
 console.log('PASS: native tracker UI rewires preserved controls/canvas without original scripts, edits 20 loop columns and syncs play/pause/stop/.trk');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Deterministic tracker state-sync regressions: rejected optimistic writes roll
// back, failed reloads retry with the native restore/content epoch, and a .trk
// load fences an in-flight structural syncAll.
(async()=>{
 const source=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const begin=source.indexOf('// TRACKER_UI_BEGIN'),end=source.indexOf('// TRACKER_UI_END',begin);
 assert(begin>=0&&end>begin,'locate production tracker UI wiring for sync regressions');
 const factory=source.slice(source.indexOf('\n',begin)+1,end);
 const lib={};vm.runInNewContext(factory+'\nglobalThis.createTrackerUi=createTrackerUi;',lib);
 const makeElement=(id='')=>{const listeners={};const el={id,disabled:true,title:'Unavailable in this preview',value:'',checked:true,textContent:'',width:0,height:0,style:{},dataset:{},children:[],attrs:{},listeners,
  classList:{toggle(){},add(){},remove(){}},
  addEventListener(type,fn){(listeners[type]??=[]).push(fn);},
  emit(type,event={}){for(const fn of listeners[type]||[])fn(event);},
  setAttribute(name,value){this.attrs[name]=String(value);},
  getAttribute(name){return this.attrs[name]??null;},
  removeAttribute(name){if(name==='title')delete this.title;delete this.attrs[name];},
  replaceChildren(...nodes){this.children=nodes;},
  appendChild(node){this.children.push(node);return node;},
  click(){this.clicked=(this.clicked||0)+1;}};return el;};
 const build=()=>{
  const dom=Object.fromEntries(['trackerPlayBtn','trackerStopBtn','trackerSongModeBtn','trackerPatternModeBtn','patternSelect','trackerSequenceInput','trackerAddRowBtn','trackerFollow','loadSongFile','trackerRunState','trackerModeState','trackerPatternInfo','trackerCanvas'].map(id=>[id,makeElement(id)]));
  dom.trackerFollow.checked=true;dom.loadSongFile.value='';dom.loadSongFile.files=[];
  dom.trackerRunState.dataset={};const runStrong=makeElement('run-strong');dom.trackerRunState.querySelector=selector=>selector==='strong'?runStrong:null;
  const transportButtons=[dom.trackerPlayBtn,dom.trackerStopBtn,makeElement('saveSong'),makeElement('loadSong')];
  const patternButtons=[makeElement('addPattern'),makeElement('clonePattern'),makeElement('deletePattern')];
  const drawn=[];
  const ctx={fillStyle:'',strokeStyle:'',font:'',textAlign:'',
   resetTransform(){},setTransform(){},scale(){},fillRect(){},beginPath(){},moveTo(){},lineTo(){},stroke(){},
   fillText(text,x,y){drawn.push({text:String(text),x,y});}};
  dom.trackerCanvas.width=0;dom.trackerCanvas.height=0;
  dom.trackerCanvas.getContext=()=>ctx;
  dom.trackerCanvas.getBoundingClientRect=()=>({left:10,top:20,width:670,height:276});
  const document={activeElement:null,
   getElementById:id=>dom[id]??null,
   querySelectorAll:selector=>selector==='.tracker-transport-actions button'?transportButtons:selector==='.tracker-pattern-actions button'?patternButtons:[],
   createElement:tag=>makeElement(tag)};
  const nativeState={patterns:[{rows:2,data:{'0_0':'MUT','1_0':'UNM'}},{rows:1,data:{'0_1':'ON'}}],playlist:[0,1],mode:'pattern',selected:0,revision:5,epoch:1,playing:false,row:0,playlistIndex:0};
  const control={reject:null,failGets:0,failStatus:0,holdPatternIndex:null,pendingPatternResolve:null};
  const calls=[],notices=[],savedBlobs=[];
  const cloneSong=()=>({version:1,type:'ascii_tracker_song',loopColumns:20,droneColumns:0,playlist:nativeState.playlist.slice(),patterns:nativeState.patterns.map(p=>({rows:p.rows,data:{...p.data}}))});
  const status=()=>({epoch:nativeState.epoch,revision:nativeState.revision,patternCount:nativeState.patterns.length,playlistLength:nativeState.playlist.length,selectedPattern:nativeState.selected,mode:nativeState.mode,playing:nativeState.playing,row:nativeState.row,playlistIndex:nativeState.playlistIndex,pattern:nativeState.selected});
  const codes={N:'ON',F:'OFF',M:'MUT',U:'UNM',L:'LOP'};
  const decode=request=>{const data={},rows=Number(request.rows),text=String(request.data||'');for(let row=0;row<rows;++row)for(let col=0;col<20;++col){const ch=text[row*20+col];if(ch&&ch!=='.'&&codes[ch])data[`${row}_${col}`]=codes[ch];}return{rows,data};};
  const rpc=async request=>{
   calls.push(JSON.parse(JSON.stringify(request)));
   if(request.operation!=='tracker')return {ok:true};
   const action=request.action;
   if(action==='get'){
    if(control.failGets>0){--control.failGets;return {ok:false,error:'fetch failed'};}
    return {ok:true,song:cloneSong(),tracker:status()};
   }
   if(action==='status'){
    if(control.failStatus>0){--control.failStatus;return {ok:false,error:'status failed'};}
    return {ok:true,tracker:status()};
   }
   if(control.reject===action)return {ok:false,error:'rejected '+action};
   if(action==='setPattern'){
    const plan=decode(request);
    if(request.index>nativeState.patterns.length)return {ok:false,error:'Pattern gap'};
    if(request.index===nativeState.patterns.length)nativeState.patterns.push(plan);
    else nativeState.patterns[request.index]=plan;
    nativeState.revision++;
    if(control.holdPatternIndex===request.index&&!control.pendingPatternResolve)
     return new Promise(resolve=>{control.pendingPatternResolve=()=>resolve({ok:true,tracker:status()});});
    return {ok:true,tracker:status()};
   }
   if(action==='deletePattern'){
    if(request.index<0||request.index>=nativeState.patterns.length)return {ok:false,error:'Invalid tracker pattern index'};
    nativeState.patterns.splice(request.index,1);
    nativeState.playlist=nativeState.playlist.map(entry=>entry>request.index?entry-1:entry).filter(entry=>entry<nativeState.patterns.length);
    if(!nativeState.playlist.length)nativeState.playlist=[0];
    nativeState.revision++;return {ok:true,tracker:status()};
   }
   if(action==='setPlaylist'){
    nativeState.playlist=Array.isArray(request.playlist)?request.playlist.slice():[0];
    nativeState.revision++;return {ok:true,tracker:status()};
   }
   if(action==='setMode'){
    nativeState.mode=request.mode==='pattern'?'pattern':'song';
    nativeState.revision++;return {ok:true,tracker:status()};
   }
   if(action==='selectPattern'){
    nativeState.selected=Number(request.index)||0;
    nativeState.revision++;return {ok:true,tracker:status()};
   }
   if(action==='setCell'){
    const p=nativeState.patterns[request.pattern];
    if(p){if(request.command==='---')delete p.data[`${request.row}_${request.column}`];else p.data[`${request.row}_${request.column}`]=request.command;}
    nativeState.revision++;return {ok:true,tracker:status()};
   }
   if(action==='play'){
    if(request.row!==undefined)nativeState.row=Number(request.row)||0;
    if(request.playlistIndex!==undefined)nativeState.playlistIndex=Number(request.playlistIndex)||0;
    if(request.pattern!==undefined)nativeState.selected=Number(request.pattern)||0;
    if(request.mode!==undefined)nativeState.mode=request.mode==='pattern'?'pattern':'song';
    nativeState.playing=true;nativeState.revision++;return {ok:true,started:true,tracker:status()};
   }
   if(action==='pause'||action==='stop'){
    nativeState.playing=false;if(action==='stop'){nativeState.row=0;nativeState.playlistIndex=0;}
    nativeState.revision++;return {ok:true,tracker:status()};
   }
   if(action==='load'){
    const song=request.song;
    if(!song||typeof song!=='object'||Array.isArray(song)||!Array.isArray(song.patterns)||!song.patterns.length)
     return {ok:false,error:'Invalid song patterns'};
    const patterns=[];
    for(const pattern of song.patterns){
     if(!pattern||!Number.isInteger(pattern.rows)||pattern.rows<1||!pattern.data||typeof pattern.data!=='object'||Array.isArray(pattern.data))
      return {ok:false,error:'Invalid song pattern data'};
     const data={};
     for(const [key,command] of Object.entries(pattern.data)){
      if(!/^(0|[1-9]\d*)_(0|[1-9]\d*)$/.test(key)||!['---','ON','OFF','MUT','UNM','LOP'].includes(command))
       return {ok:false,error:'Invalid song pattern cell'};
      const [row]=key.split('_').map(Number);
      if(row<0||row>=pattern.rows)return {ok:false,error:'Invalid song pattern cell'};
      data[key]=command;
     }
     patterns.push({rows:pattern.rows,data});
    }
    nativeState.patterns=patterns;
    nativeState.playlist=Array.isArray(song.playlist)&&song.playlist.length?song.playlist.slice():[0];
    if(song.mode==='pattern'||song.mode==='song')nativeState.mode=song.mode;
    nativeState.selected=0;nativeState.row=0;nativeState.playlistIndex=0;nativeState.playing=false;
    nativeState.revision++;nativeState.epoch++;
    return {ok:true,song:cloneSong(),tracker:status()};
   }
   return {ok:true,tracker:status()};
  };
  const env={rpc,notify:message=>notices.push(String(message)),document,getSnapshot:()=>({audioReady:true,generation:7,syncBpm:120,syncNum:4,syncDen:4}),
   window:{devicePixelRatio:1,alert:message=>notices.push('alert:'+message),
    Blob:function(parts){this.text=String(parts.join(''));savedBlobs.push(this.text);},
    URL:{createObjectURL:()=> 'blob:tracker-song',revokeObjectURL:()=>{}},setTimeout:fn=>0}};
  const ui=lib.createTrackerUi(env);
  return {dom,ui,calls,notices,savedBlobs,drawn,transportButtons,patternButtons,nativeState,control,status};
 };
 const flush=async(n=800)=>{for(let i=0;i<n;++i)await Promise.resolve();};
 const lastSaved=h=>{h.transportButtons[2].emit('click');assert(h.savedBlobs.length,'saved tracker blob');return JSON.parse(h.savedBlobs.at(-1));};
 // 1. Rejected optimistic cell, mode, selection, playlist and add-row edits
 // roll back to the authoritative native state.
 {
  const h=build();await flush();
  assert.equal(h.dom.trackerPatternInfo.textContent,'PAT 00 · 2 ROWS');
  h.control.reject='setCell';
  h.dom.trackerCanvas.emit('click',{clientX:10+30+16,clientY:20+20+8});await flush();
  assert.equal(h.nativeState.patterns[0].data['0_0'],'MUT','rejected cell leaves native song unchanged');
  assert.equal(lastSaved(h).patterns[0].data['0_0'],'MUT','rejected cell edit rolls back optimistic UI data');
  assert(h.notices.some(text=>text.includes('rejected setCell')),'rejected cell reports native error');
  h.control.reject=null;
  h.control.reject='setMode';
  h.dom.trackerSongModeBtn.emit('click');await flush();
  assert.equal(h.nativeState.mode,'pattern');
  assert.equal(h.dom.trackerModeState.textContent,'PATTERN MODE','rejected mode edit rolls back local mode');
  assert.equal(h.dom.trackerPlayBtn.textContent,'[P]LAY PATTERN');
  h.control.reject=null;
  h.control.reject='selectPattern';
  h.dom.patternSelect.value='1';h.dom.patternSelect.emit('change');await flush();
  assert.equal(h.nativeState.selected,0);
  assert.equal(h.dom.patternSelect.value,'0','rejected selection rolls back pattern selector');
  assert.equal(h.dom.trackerPatternInfo.textContent,'PAT 00 · 2 ROWS');
  h.control.reject=null;
  h.control.reject='setPlaylist';
  assert.equal(h.dom.trackerSequenceInput.value,'00, 01');
  h.dom.trackerSequenceInput.value='1,0';h.dom.trackerSequenceInput.emit('change');await flush();
  assert.deepEqual(h.nativeState.playlist,[0,1]);
  assert.equal(h.dom.trackerSequenceInput.value,'00, 01','rejected playlist rolls back sequence field');
  assert.deepEqual(lastSaved(h).playlist,[0,1],'rejected playlist rolls back local working playlist');
  h.control.reject=null;
  h.control.reject='setPattern';
  h.dom.trackerAddRowBtn.emit('click');await flush();
  assert.equal(h.nativeState.patterns[0].rows,2);
  assert.equal(h.dom.trackerPatternInfo.textContent,'PAT 00 · 2 ROWS','rejected add-row restores row count label');
  assert.equal(h.dom.trackerCanvas.height,20+2*16,'rejected add-row restores canvas grid height');
  assert.equal(lastSaved(h).patterns[0].rows,2,'rejected add-row restores local pattern rows');
 }
 // 2. Same revision/count/mode but different cells: a native restore/content
 // epoch refresh survives one failed get and retries until the authoritative song loads.
 {
  const h=build();await flush();
  assert.equal(lastSaved(h).patterns[0].data['0_0'],'MUT');
  h.nativeState.patterns[0].data={'0_0':'OFF','1_0':'ON'};
  h.nativeState.epoch++;
  h.control.failGets=2;
  h.ui.applyStatus({...h.status(),playing:false});await flush();
  assert.equal(lastSaved(h).patterns[0].data['0_0'],'MUT','failed status fetch keeps previous authoritative grid');
  assert(h.notices.filter(text=>text.includes('fetch failed')).length>=1,'failed status fetch reported');
  h.drawn.length=0;
  h.ui.applyStatus({...h.status(),playing:false});await flush();
  assert.equal(lastSaved(h).patterns[0].data['0_0'],'OFF','epoch refresh retries failed status fetch and loads restored cells');
  assert(h.drawn.some(entry=>entry.text==='OFF'),'restored same-revision song redraws canvas');
  const callsBefore=h.calls.length;
  h.ui.applyStatus({...h.status(),playing:false});await flush();
  assert.equal(h.calls.slice(callsBefore).filter(call=>call.operation==='tracker'&&call.action==='get').length,0,'successful epoch refresh does not refetch unchanged status');
 }
 // 3. An in-flight structural syncAll is fenced before .trk load; cancelled
 // trailing pattern/playlist/mode/selection writes never overwrite the loaded song.
 {
  const h=build();await flush();
  h.control.holdPatternIndex=2;
  h.patternButtons[0].emit('click');await flush();
  assert(h.control.pendingPatternResolve,'in-flight syncAll setPattern request is held');
  const beforeLoad=h.calls.length;
  h.dom.loadSongFile.files=[{text:async()=>JSON.stringify({type:'ascii_tracker_song',loopColumns:20,playlist:[1,0,1],patterns:[{rows:1,data:{'0_0':'ON'}},{rows:1,data:{'0_0':'OFF'}}]})}];
  h.dom.loadSongFile.emit('change',{target:h.dom.loadSongFile});await flush(1000);
  assert(!h.calls.slice(beforeLoad).some(call=>call.operation==='tracker'&&call.action==='load'),'load waits for in-flight syncAll fence');
  h.control.pendingPatternResolve();h.control.pendingPatternResolve=null;h.control.holdPatternIndex=null;
  await flush(1200);
  const loadIndex=h.calls.findIndex(call=>call.operation==='tracker'&&call.action==='load');
  assert(loadIndex>=0,'fenced .trk load dispatches after in-flight sync settles');
  assert(!h.calls.slice(loadIndex+1).some(call=>call.operation==='tracker'&&['setPattern','deletePattern','setPlaylist','setMode','selectPattern'].includes(call.action)),'cancelled syncAll sends no stale writes after .trk load');
  const finalSong=lastSaved(h);
  assert.deepEqual(finalSong.playlist,[1,0,1],'loaded playlist survives fenced syncAll');
  assert.equal(finalSong.patterns.length,2);assert.equal(finalSong.patterns[0].data['0_0'],'ON');assert.equal(finalSong.patterns[1].data['0_0'],'OFF');
  assert.equal(h.dom.trackerSequenceInput.value,'01, 00, 01');
  assert.equal(h.dom.patternSelect.children.length,2);
 }
 console.log('PASS: native tracker UI rolls back rejected optimistic edits, retries failed status fetches with restore/content epoch and fences syncAll before .trk load');
})().catch(error=>{console.error(error);process.exitCode=1;});


// CONFIG workspace audio-device and persistent multi-folder plugin settings.
{
 const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 for(const id of ['native-config-extra','native-config-audio-type','native-config-audio-output','native-config-audio-input','native-config-audio-rate','native-config-audio-buffer','native-config-audio-apply','native-config-audio-restart','native-config-audio-refresh','native-config-plugin-path','native-config-plugin-add','native-config-plugin-browse','native-config-plugin-scan','native-config-plugin-cancel','native-config-plugin-list','native-config-plugin-status'])
  assert(looper.includes(id),'CONFIG exposes '+id);
 assert(looper.includes("operation:'audioConfig',action:'get'")&&looper.includes("operation:'audioConfig',action:'set'")&&looper.includes("operation:'audioConfig',action:'restart'"),'CONFIG audio device uses the shared audioConfig native operation');
 for(const action of ['getPaths','addPath','removePath','browsePath','scanFolders','cancelScan','scanResult'])
  assert(looper.includes("action:'"+action+"'"),'CONFIG plugin folders uses '+action);
 assert(looper.includes('presetCatalog?.chain?.loop')&&looper.includes('curated:true'),'loop curated chain selections route through the shared signalChain preset command with curated marker');
 console.log('PASS: CONFIG audio-device and persistent multi-folder plugin controls use shared native operations without replacing Inputs & Plugins');
}
// CONFIG folder feedback must keep warning suffixes visible after a completed scan
// without outranking active scan or folder-chooser status.
(async()=>{
 const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const from=looper.indexOf('        function pluginScanStatusKey(scan){');
 const to=looper.indexOf('        loadNativeAudioConfig();',from);
 assert(from>=0&&to>from,'Locate native config plugin status policy');
 const makeEl=id=>{const el={id,style:{},dataset:{},attributes:{},children:[],textContent:'',value:'',disabled:false,_listeners:{},
  addEventListener(type,fn){(this._listeners[type]??=[]).push(fn);},
  async emit(type,event={}){for(const fn of this._listeners[type]||[])await fn({preventDefault(){},...event});},
  append(...nodes){this.children.push(...nodes);},
  replaceChildren(){this.children=[];},
  setAttribute(name,value){this.attributes[name]=value;}};return el;};
 const elements=Object.fromEntries(['native-config-plugin-path','native-config-plugin-add','native-config-plugin-browse','native-config-plugin-scan','native-config-plugin-cancel','native-config-plugin-list','native-config-plugin-status'].map(id=>[id,makeEl(id)]));
 const calls=[],notices=[];let refreshCalls=0;let replies={};
 const context={
  document:{getElementById:id=>elements[id],createElement:tag=>makeEl(tag)},
  configPluginPath:elements['native-config-plugin-path'],configPluginAdd:elements['native-config-plugin-add'],
  configPluginBrowse:elements['native-config-plugin-browse'],configPluginScan:elements['native-config-plugin-scan'],
  configPluginCancel:elements['native-config-plugin-cancel'],configPluginList:elements['native-config-plugin-list'],
  configPluginStatus:elements['native-config-plugin-status'],
  configPluginFoldersKey:'',configPluginActionBusy:false,configPluginFeedback:null,
  snapshot:{pluginScanFolders:['/base'],pluginScan:{active:false,serial:2,completedSerial:2,status:'Scan complete: 3 plugins discovered',error:'',chooserOpen:false,chooserStatus:''}},
  rpc:async request=>{calls.push(request);return replies[request.action];},
  notify:message=>notices.push(message),
 };
 context.refresh=()=>{refreshCalls++;context.__render();};
 vm.runInNewContext(looper.slice(from,to)+'\nglobalThis.__render=renderNativeConfigPluginState;',context);
 const status=context.configPluginStatus;
 context.__render();
 assert.equal(status.textContent,'Scan complete: 3 plugins discovered');
 context.configPluginPath.value='/new';
 replies.addPath={ok:true,folders:['/base','/new'],warning:'already indexed'};
 await elements['native-config-plugin-add'].emit('click');
 assert.equal(status.textContent,'Added plugin scan folder (already indexed)','addPath warning suffix is shown');
 context.__render();context.__render();
 assert.equal(status.textContent,'Added plugin scan folder (already indexed)','completed-scan status does not overwrite addPath warning feedback');
 context.configPluginPath.value='/other';
 replies.addPath={ok:true,folders:['/base','/new','/other']};
 await elements['native-config-plugin-add'].emit('click');
 assert.equal(status.textContent,'Added plugin scan folder','normal addPath success stays warning-free');
 context.__render();
 assert.equal(status.textContent,'Added plugin scan folder','completed-scan status does not overwrite addPath success feedback');
 context.__render();
 const removeRow=context.configPluginList.children.find(row=>row.children[0]?.textContent==='/base');
 assert(removeRow&&typeof removeRow.children[1].emit==='function','folder row exposes REMOVE control');
 replies.removePath={ok:true,folders:['/new','/other'],warning:'folder missing on disk'};
 await removeRow.children[1].emit('click');
 assert.equal(status.textContent,'Removed plugin scan folder (folder missing on disk)','removePath warning suffix survives immediate refresh');
 context.__render();
 assert.equal(status.textContent,'Removed plugin scan folder (folder missing on disk)','completed-scan status does not overwrite removePath warning feedback');
 context.snapshot.pluginScan={active:true,serial:4,completedSerial:2,status:'Scanning 2 plugin folders...',error:'',chooserOpen:false,chooserStatus:''};
 context.__render();
 assert.equal(status.textContent,'Scanning 2 plugin folders...','active scan status outranks local folder feedback');
 context.snapshot.pluginScan={active:false,serial:4,completedSerial:4,status:'Scan complete: 5 plugins discovered',error:'',chooserOpen:false,chooserStatus:''};
 context.__render();
 assert.equal(status.textContent,'Scan complete: 5 plugins discovered','new completed scan replaces suppressed folder feedback');
 context.configPluginPath.value='/x';
 replies.addPath={ok:true,folders:['/new','/other','/x'],warning:'warn'};
 await elements['native-config-plugin-add'].emit('click');
 assert.equal(status.textContent,'Added plugin scan folder (warn)');
 context.snapshot.pluginScan={...context.snapshot.pluginScan,chooserOpen:true,chooserStatus:''};
 context.__render();
 assert.equal(status.textContent,'Choose a folder in the native dialog...','folder chooser fallback outranks local folder feedback');
 context.snapshot.pluginScan={...context.snapshot.pluginScan,chooserStatus:'Custom chooser status'};
 context.__render();
 assert.equal(status.textContent,'Custom chooser status','folder chooser status outranks local folder feedback');
 assert.equal(notices.length,0);
 console.log('PASS: CONFIG folder add/remove warning suffixes stay visible after completed scans while active scan and chooser status retain precedence');
})().catch(error=>{console.error(error);process.exitCode=1;});

// CONFIG folder chooser completion plus authoritative add/remove replies must
// stay coherent with completed-scan status and cleanup warnings.
(async()=>{
 const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const from=looper.indexOf('        function pluginScanStatusKey(scan){');
 const to=looper.indexOf('        loadNativeAudioConfig();',from);
 assert(from>=0&&to>from,'Locate native config plugin status policy');
 const makeEl=id=>{const el={id,style:{},dataset:{},attributes:{},children:[],textContent:'',value:'',disabled:false,_listeners:{},
  addEventListener(type,fn){(this._listeners[type]??=[]).push(fn);},
  async emit(type,event={}){for(const fn of this._listeners[type]||[])await fn({preventDefault(){},...event});},
  append(...nodes){this.children.push(...nodes);},
  replaceChildren(){this.children=[];},
  setAttribute(name,value){this.attributes[name]=value;}};return el;};
 const elements=Object.fromEntries(['native-config-plugin-path','native-config-plugin-add','native-config-plugin-browse','native-config-plugin-scan','native-config-plugin-cancel','native-config-plugin-list','native-config-plugin-status'].map(id=>[id,makeEl(id)]));
 const calls=[],notices=[];let replies={};
 const context={
  document:{getElementById:id=>elements[id],createElement:tag=>makeEl(tag)},
  configPluginPath:elements['native-config-plugin-path'],configPluginAdd:elements['native-config-plugin-add'],
  configPluginBrowse:elements['native-config-plugin-browse'],configPluginScan:elements['native-config-plugin-scan'],
  configPluginCancel:elements['native-config-plugin-cancel'],configPluginList:elements['native-config-plugin-list'],
  configPluginStatus:elements['native-config-plugin-status'],
  configPluginFoldersKey:'',configPluginActionBusy:false,configPluginFeedback:null,
  snapshot:{pluginScanFolders:['/base'],pluginScan:{active:false,serial:5,completedSerial:5,status:'Scan complete: 3 plugins discovered',error:'',chooserOpen:false,chooserStatus:''}},
  rpc:async request=>{calls.push(request);return replies[request.action];},
  notify:message=>notices.push(message),
 };
 context.refresh=()=>{context.__render();};
 vm.runInNewContext(looper.slice(from,to)+'\nglobalThis.__render=renderNativeConfigPluginState;',context);
 const status=context.configPluginStatus;
 context.__render();
 assert.equal(status.textContent,'Scan complete: 3 plugins discovered');
 // Opening the native chooser applies its authoritative state and shows the placeholder.
 replies.browsePath={ok:true,chooserOpen:true,scanState:{active:false,serial:5,completedSerial:5,status:'Scan complete: 3 plugins discovered',error:'',chooserOpen:true,chooserStatus:''}};
 await elements['native-config-plugin-browse'].emit('click');
 assert.equal(context.snapshot.pluginScan.chooserOpen,true,'browsePath reply applies chooser state');
 assert.equal(status.textContent,'Choose a folder in the native dialog...','open chooser shows placeholder');
 // Closing with an added folder completion outranks the stale completed-scan text.
 context.snapshot.pluginScan={active:false,serial:5,completedSerial:5,status:'Scan complete: 3 plugins discovered',error:'',chooserOpen:false,chooserStatus:'Added plugin folder: /picked'};
 context.__render();context.__render();
 assert.equal(status.textContent,'Added plugin folder: /picked','chooser completion survives repeated status polls');
 // Active scan retains precedence and retires the older chooser completion.
 context.snapshot.pluginScan={active:true,serial:6,completedSerial:5,status:'Scanning 2 plugin folders...',error:'',chooserOpen:false,chooserStatus:'Added plugin folder: /picked'};
 context.__render();
 assert.equal(status.textContent,'Scanning 2 plugin folders...','active scan outranks chooser completion');
 context.snapshot.pluginScan={active:false,serial:6,completedSerial:6,status:'Scan complete: 4 plugins discovered',error:'',chooserOpen:false,chooserStatus:'Added plugin folder: /picked'};
 context.__render();
 assert.equal(status.textContent,'Scan complete: 4 plugins discovered','new completed scan replaces retired chooser completion');
 // Cancellation and error completions from the backend are surfaced after close.
 context.snapshot.pluginScan={active:false,serial:6,completedSerial:6,status:'Scan complete: 4 plugins discovered',error:'',chooserOpen:true,chooserStatus:''};
 context.__render();
 assert.equal(status.textContent,'Choose a folder in the native dialog...');
 context.snapshot.pluginScan={active:false,serial:6,completedSerial:6,status:'Scan complete: 4 plugins discovered',error:'',chooserOpen:false,chooserStatus:'Folder selection cancelled'};
 context.__render();context.__render();
 assert.equal(status.textContent,'Folder selection cancelled','chooser cancellation completion is surfaced');
 context.snapshot.pluginScan={active:false,serial:6,completedSerial:6,status:'Scan complete: 4 plugins discovered',error:'',chooserOpen:true,chooserStatus:''};
 context.__render();
 context.snapshot.pluginScan={active:false,serial:6,completedSerial:6,status:'Scan complete: 4 plugins discovered',error:'',chooserOpen:false,chooserStatus:'Folder is not readable'};
 context.__render();context.__render();
 assert.equal(status.textContent,'Folder is not readable','chooser error completion is surfaced');
 // addPath/removePath replies advance the authoritative scan state while cleanup feedback stays visible.
 context.snapshot.pluginScan={active:false,serial:7,completedSerial:7,status:'Scan complete: 2 plugins discovered',error:'',chooserOpen:false,chooserStatus:''};
 context.__render();
 assert.equal(status.textContent,'Scan complete: 2 plugins discovered');
 context.configPluginPath.value='/new';
 replies.addPath={ok:true,folders:['/base','/new'],warning:'already indexed',scanState:{active:false,serial:8,completedSerial:8,status:'Scan complete: 3 plugins discovered',error:'',chooserOpen:false,chooserStatus:''}};
 await elements['native-config-plugin-add'].emit('click');
 assert.equal(status.textContent,'Added plugin scan folder (already indexed)','addPath warning shown');
 assert.deepEqual(context.snapshot.pluginScanFolders,['/base','/new'],'addPath reply folders applied');
 assert.equal(context.snapshot.pluginScan.serial,8,'addPath reply scanState applied');
 context.__render();context.__render();
 assert.equal(status.textContent,'Added plugin scan folder (already indexed)','addPath warning keyed to authoritative reply scanState survives completed scan');
 assert.equal(context.configPluginList.children.length,2,'folder rows render from reply folders');
 context.configPluginPath.value='/clean';
 replies.addPath={ok:true,folders:['/base','/new','/clean'],scanState:{active:false,serial:9,completedSerial:9,status:'Scan complete: 5 plugins discovered',error:'',chooserOpen:false,chooserStatus:''}};
 await elements['native-config-plugin-add'].emit('click');
 assert.equal(status.textContent,'Added plugin scan folder','normal addPath success stays warning-free');
 assert.equal(context.snapshot.pluginScan.serial,9,'normal addPath reply scanState applied');
 context.__render();context.__render();
 assert.equal(status.textContent,'Added plugin scan folder','normal addPath success survives completed scan');
 const removeRow=context.configPluginList.children.find(row=>row.children[0]?.textContent==='/base');
 assert(removeRow&&typeof removeRow.children[1].emit==='function','folder row exposes REMOVE control');
 replies.removePath={ok:true,folders:['/new','/clean'],warning:'folder missing on disk',scanState:{active:false,serial:10,completedSerial:10,status:'Scan complete: 6 plugins discovered',error:'',chooserOpen:false,chooserStatus:''}};
 await removeRow.children[1].emit('click');
 assert.equal(status.textContent,'Removed plugin scan folder (folder missing on disk)','removePath warning shown');
 assert.deepEqual(context.snapshot.pluginScanFolders,['/new','/clean'],'removePath reply folders applied');
 assert.equal(context.snapshot.pluginScan.serial,10,'removePath reply scanState applied');
 context.__render();context.__render();
 assert.equal(status.textContent,'Removed plugin scan folder (folder missing on disk)','removePath warning keyed to authoritative reply scanState survives completed scan');
 const removeClean=context.configPluginList.children.find(row=>row.children[0]?.textContent==='/clean');
 assert(removeClean,'rebuilt folder rows include remaining folders');
 replies.removePath={ok:true,folders:['/new'],scanState:{active:false,serial:11,completedSerial:11,status:'Scan complete: 7 plugins discovered',error:'',chooserOpen:false,chooserStatus:''}};
 await removeClean.children[1].emit('click');
 assert.equal(status.textContent,'Removed plugin scan folder','normal removePath success stays warning-free');
 assert.equal(context.snapshot.pluginScan.serial,11,'normal removePath reply scanState applied');
 context.__render();context.__render();
 assert.equal(status.textContent,'Removed plugin scan folder','normal removePath success survives completed scan');
 // A genuinely newer completed scan still replaces local feedback.
 context.snapshot.pluginScan={active:false,serial:12,completedSerial:12,status:'Scan complete: 8 plugins discovered',error:'',chooserOpen:false,chooserStatus:''};
 context.__render();
 assert.equal(status.textContent,'Scan complete: 8 plugins discovered','newer completed scan replaces folder feedback');
 assert.equal(notices.length,0);
 console.log('PASS: CONFIG chooser completion and authoritative add/remove reply state stay coherent with scan status and cleanup feedback');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Completed Config persistent-folder scans hand authoritative scanResult state
// to the existing Inputs & Plugins scan-results list without another discovery
// scan; active/cancel/error/truncated/stale-generation and repeated renders stay coherent.
(async()=>{
 const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const configFrom=looper.indexOf('        function pluginScanStatusKey(scan){');
 const configTo=looper.indexOf('        loadNativeAudioConfig();',configFrom);
 const renderFrom=looper.indexOf('        function renderPluginScanResults(){');
 const renderTo=looper.indexOf('        async function scanPlugins(){',renderFrom);
 assert(configFrom>=0&&configTo>configFrom&&renderFrom>=0&&renderTo>renderFrom,'Locate shared scan-result handoff and renderer');
 const makeEl=id=>{const el={id,style:{},dataset:{},attributes:{},children:[],textContent:'',value:'',disabled:false,_listeners:{},_replaced:0,
  addEventListener(type,fn){(this._listeners[type]??=[]).push(fn);},
  async emit(type,event={}){for(const fn of this._listeners[type]||[])await fn({preventDefault(){},...event});},
  append(...nodes){this.children.push(...nodes);},
  replaceChildren(){this.children=[];this._replaced++;},
  setAttribute(name,value){this.attributes[name]=value;},
  getAttribute(name){return this.attributes[name]??null;}};return el;};
 const makeHarness=()=>{
  const elements=Object.fromEntries(['native-config-plugin-path','native-config-plugin-add','native-config-plugin-browse','native-config-plugin-scan','native-config-plugin-cancel','native-config-plugin-list','native-config-plugin-status'].map(id=>[id,makeEl(id)]));
  const pluginScanResultsEl=makeEl('native-plugin-scan-results');
  const status={text:''},notices=[],calls=[],added=[],refreshStates=[];
  let replies={};
  const context={
   document:{getElementById:id=>elements[id],createElement:tag=>makeEl(tag)},
   configPluginPath:elements['native-config-plugin-path'],configPluginAdd:elements['native-config-plugin-add'],
   configPluginBrowse:elements['native-config-plugin-browse'],configPluginScan:elements['native-config-plugin-scan'],
   configPluginCancel:elements['native-config-plugin-cancel'],configPluginList:elements['native-config-plugin-list'],
   configPluginStatus:elements['native-config-plugin-status'],
   configPluginFoldersKey:'',configPluginActionBusy:false,configPluginFeedback:null,configPluginChooserFeedback:null,configPluginChooserSeenStatus:'',
   snapshot:{pluginScanFolders:['/base'],pluginScan:{active:false,serial:0,completedSerial:0,status:'Idle',error:'',chooserOpen:false,chooserStatus:''}},
   pluginScanResultsEl,
   setPluginStatus:message=>{status.text=String(message??'');},
   addPlugin:plugin=>{added.push(plugin);},
   notify:message=>notices.push(message),
   rpc:async request=>{calls.push(request);if(Object.prototype.hasOwnProperty.call(replies,request.action))return replies[request.action](request);throw Error('Unexpected rpc '+request.action);},
   setTimeout:fn=>{fn();},
  };
  context.refresh=()=>{refreshStates.push(context.__scanState?.());context.__renderConfig?.();context.__renderScan?.();};
  vm.runInNewContext(looper.slice(configFrom,configTo)+'\n'+looper.slice(renderFrom,renderTo)+`
var pluginScanButtons=[];
globalThis.__renderConfig=renderNativeConfigPluginState;
globalThis.__renderScan=renderPluginScanResults;
globalThis.__applyScan=applyPluginScanResult;
globalThis.__beginScan=beginPluginScanActive;
globalThis.__reconcileScan=reconcilePluginScanSnapshot;
globalThis.__scanState=()=>({results:pluginScanResults,performed:pluginScanPerformed,key:pluginScanKey,applied:pluginScanAppliedSerial,active:pluginScanActiveSerial,fetching:pluginScanFetchSerial,empty:pluginScanEmptyNote});
`,context);
  return {context,elements,pluginScanResultsEl,status,notices,calls,added,refreshStates,setReplies:r=>{replies=r;},emitClick:async el=>{for(const fn of el._listeners.click||[])await fn({preventDefault(){}});}};
 };
 const settle=()=>new Promise(resolve=>setImmediate(resolve));
 // 1. Config folder scan completion hands off the authoritative plugins and status
 //    to the existing scan-results list and ADD control without an Inputs SCAN.
 {
  const h=makeHarness();
  h.context.__renderScan();
  assert.equal(h.pluginScanResultsEl.children.length,1);
  assert.equal(h.pluginScanResultsEl.children[0].textContent,'No scan results yet. Use SCAN to read installed VST3/LV2 plugin metadata.');
  const serial=9;
  const pluginA={format:'LV2',identifier:'http://aion.invalid/handoff/lv2',name:'Handoff LV2',manufacturer:'Aion',uniqueId:11,isInstrument:true};
  const pluginB={format:'VST3',identifier:'handoff.vst3',name:'Handoff VST3',manufacturer:'Aion',uniqueId:22,isInstrument:false};
  const activeState={active:true,serial,completedSerial:8,status:'Scanning 2 plugin folders...',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  const completeState={active:false,serial,completedSerial:serial,status:'Scan complete: 2 plugins discovered',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  let polls=0;
  h.setReplies({
   scanFolders:()=>({ok:true,scanning:true,scanState:activeState}),
   scanResult:()=>{
    polls++;
    if(polls===1)return {ok:true,scanState:{...activeState,status:'Scanning 2 plugin folders...'},plugins:[],truncated:false,error:'',status:'Scanning 2 plugin folders...',completedSerial:8};
    return {ok:true,scanState:completeState,plugins:[pluginA,pluginB],truncated:false,error:'',status:completeState.status,completedSerial:serial};
   },
  });
  await h.emitClick(h.elements['native-config-plugin-scan']);
  assert.equal(polls,2,'Config scanning loop polls to authoritative completion');
  assert.equal(h.calls.filter(call=>call.action==='scanFolders').length,1,'Config folder scan started exactly once');
  assert.equal(h.calls.some(call=>call.action==='scan'),false,'no second Inputs & Plugins discovery scan is started');
  assert.equal(h.status.text,'Scan complete: 2 plugins discovered: 2 plugins','Inputs & Plugins status reports authoritative count');
  assert.equal(h.elements['native-config-plugin-status'].textContent,'Scan complete: 2 plugins discovered','Config status keeps its own scan text');
  let scan=h.context.__scanState();
  assert(scan.performed&&scan.applied===serial&&scan.active===0&&scan.results.length===2,'handoff applies authoritative plugins and generation');
  assert.equal(scan.results[0].name,'Handoff LV2');assert.equal(scan.results[1].name,'Handoff VST3');
  assert.equal(h.pluginScanResultsEl.children.length,2,'scan-results list shows both discovered plugins');
  const [rowA,rowB]=h.pluginScanResultsEl.children;
  assert.equal(rowA.id,'native-plugin-scan-row-0');assert.equal(rowA.dataset.format,'LV2');assert.equal(rowA.dataset.type,'instrument');
  assert(rowA.children[0].textContent.includes('Handoff LV2')&&rowA.children[2].textContent==='ADD','existing row/name/meta/ADD markup is reused');
  assert.equal(rowB.id,'native-plugin-scan-row-1');assert.equal(rowB.dataset.format,'VST3');assert.equal(rowB.dataset.type,'effect');
  const beforeRows=h.pluginScanResultsEl.children.slice();
  const beforeReplaced=h.pluginScanResultsEl._replaced;
  h.context.__renderScan();h.context.__renderScan();h.context.refresh();h.context.__renderScan();
  assert.deepEqual(h.pluginScanResultsEl.children,beforeRows,'repeated renders reuse the same row elements');
  assert.equal(h.pluginScanResultsEl._replaced,beforeReplaced,'repeated renders do not rebuild the list DOM');
  assert.equal(h.status.text,'Scan complete: 2 plugins discovered: 2 plugins','repeated renders keep the truthful completed status');
  await h.emitClick(rowA.children[2]);
  assert.equal(h.added.length,1);assert.equal(h.added[0].name,'Handoff LV2','existing ADD control adds the handed-off plugin');
  const stale={ok:true,scanState:{active:false,serial:8,completedSerial:8,status:'Scan complete: 1 plugins discovered',error:'',truncated:false},plugins:[pluginB],truncated:false,error:'',status:'Scan complete: 1 plugins discovered',completedSerial:8};
  assert.equal(h.context.__applyScan(stale,stale.scanState),false,'older completedSerial is rejected as stale');
  assert.equal(JSON.stringify(h.context.__scanState().results),JSON.stringify(scan.results),'stale completion cannot replace applied results');
  assert.equal(h.status.text,'Scan complete: 2 plugins discovered: 2 plugins','stale completion cannot overwrite applied status');
  assert.equal(h.notices.length,0);
 }
 // 2. Active scans clear stale discoveries; cancel/error/truncated/superseded
 //    completions stay truthful and never restore older rows or status.
 {
  const h=makeHarness();
  const firstPlugin={format:'LV2',identifier:'http://aion.invalid/first',name:'First',uniqueId:1,isInstrument:true};
  const completeFirst={ok:true,scanState:{active:false,serial:10,completedSerial:10,status:'Scan complete: 1 plugins discovered',error:'',truncated:false},plugins:[firstPlugin],truncated:false,error:'',status:'Scan complete: 1 plugins discovered',completedSerial:10};
  assert.equal(h.context.__applyScan(completeFirst,completeFirst.scanState),true);
  h.context.__renderScan();
  assert.equal(h.pluginScanResultsEl.children.length,1);
  const activeState={active:true,serial:11,completedSerial:10,status:'Scanning 2 plugin folders...',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  assert.equal(h.context.__beginScan(activeState),true,'new active scan begins');
  assert.equal(h.context.__beginScan(activeState),false,'repeated active poll for same serial is idempotent');
  h.context.__renderScan();
  assert.equal(h.context.__scanState().results.length,0,'active scan retires stale discoveries');
  assert.equal(h.context.__scanState().performed,false,'active scan does not present stale performed results');
  assert.equal(h.pluginScanResultsEl.children.length,1);
  assert(h.pluginScanResultsEl.children[0].textContent.startsWith('No scan results yet'),'active scan cannot show stale rows as current');
  assert.equal(h.status.text,'Scanning 2 plugin folders...','active scan status replaces stale completion');
  const stillActive={ok:true,scanState:{...activeState},plugins:[firstPlugin],truncated:false,error:'',status:'Scanning 2 plugin folders...',completedSerial:10};
  assert.equal(h.context.__applyScan(stillActive,stillActive.scanState),false,'still-active reply never applies stale discoveries');
  assert.equal(h.context.__scanState().results.length,0,'still-active reply cannot populate results');
  const cancelled={ok:true,scanState:{active:false,serial:11,completedSerial:11,status:'Scan cancelled',error:'Plugin scan cancelled',truncated:false},plugins:[],truncated:false,error:'Plugin scan cancelled',status:'Scan cancelled',completedSerial:11};
  assert.equal(h.context.__applyScan(cancelled,cancelled.scanState),true);
  assert.equal(h.status.text,'Scan cancelled: 0 plugins (Plugin scan cancelled)','cancel status is truthful');
  assert.equal(h.context.__scanState().results.length,0,'cancelled scan retains no stale discoveries');
  assert.equal(h.context.__scanState().empty,'Scan cancelled; no plugins were added to the current results.');
  h.context.__renderScan();
  assert.equal(h.pluginScanResultsEl.children[0].textContent,'Scan cancelled; no plugins were added to the current results.');
  assert.equal(h.context.__applyScan(cancelled,cancelled.scanState),false,'repeated cancelled completion is ignored');
  assert.equal(h.status.text,'Scan cancelled: 0 plugins (Plugin scan cancelled)','repeated cancel poll keeps truthful status');
  assert.equal(h.context.__beginScan({...activeState,serial:12,status:'Scanning 1 plugin folder...'}),true);
  const failed={ok:true,scanState:{active:false,serial:12,completedSerial:12,status:'Scan failed: Hosted plugin discovery failed',error:'Hosted plugin discovery failed',truncated:false},plugins:[],truncated:false,error:'Hosted plugin discovery failed',status:'Scan failed: Hosted plugin discovery failed',completedSerial:12};
  assert.equal(h.context.__applyScan(failed,failed.scanState),true);
  assert.equal(h.status.text,'Scan failed: Hosted plugin discovery failed: 0 plugins (Hosted plugin discovery failed)','failure status includes error');
  assert.equal(h.context.__scanState().empty,'Scan failed; no plugins were added to the current results.');
  assert.equal(h.context.__beginScan({...activeState,serial:13,status:'Scanning 2 plugin folders...'}),true);
  const truncatedState={active:false,serial:13,completedSerial:13,status:'Scan complete: 3 plugins discovered (truncated)',error:'',truncated:true,chooserOpen:false,chooserStatus:''};
  const truncatedReply={ok:true,scanState:truncatedState,plugins:[firstPlugin,{format:'VST3',identifier:'trunc.vst3',name:'Truncated',uniqueId:2,isInstrument:false}],truncated:true,error:'',status:truncatedState.status,completedSerial:13};
  assert.equal(h.context.__applyScan(truncatedReply,truncatedReply.scanState),true);
  assert.equal(h.status.text,'Scan complete: 3 plugins discovered (truncated): 2 plugins (results truncated)','truncated count and status are truthful');
  assert.equal(h.context.__scanState().results.length,2);
  assert.equal(h.context.__applyScan(truncatedReply,truncatedReply.scanState),false,'repeated truncated completion is ignored');
  assert.equal(h.context.__beginScan({...activeState,serial:14,status:'Scanning 3 plugin folders...'}),true);
  assert.equal(h.status.text,'Scanning 3 plugin folders...');
  assert.equal(h.context.__applyScan(truncatedReply,truncatedReply.scanState),false,'superseded completion is rejected while newer scan is active');
  assert.equal(h.context.__scanState().results.length,0,'superseded completion cannot restore results');
  assert.equal(h.status.text,'Scanning 3 plugin folders...','superseded completion cannot overwrite newer active status');
  assert.equal(h.notices.length,0);
 }
 // 3. Snapshot fallback fetches the cached scanResult once per completed serial,
 //    ignores repeated polls/stale active snapshots and refreshes the list.
 {
  const h=makeHarness();
  const serial=21;
  const plugin={format:'VST3',identifier:'snapshot.vst3',name:'From Snapshot',manufacturer:'Aion',uniqueId:5,isInstrument:false};
  const doneState={active:false,serial,completedSerial:serial,status:'Scan complete: 1 plugins discovered',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  let fetches=0;
  h.setReplies({scanResult:()=>{fetches++;return {ok:true,scanState:doneState,plugins:[plugin],truncated:false,error:'',status:doneState.status,completedSerial:serial};}});
  const snapshotDone={active:false,serial,completedSerial:serial,status:doneState.status,error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  assert.equal(h.context.__reconcileScan(snapshotDone),true,'completed snapshot triggers cached result handoff');
  assert.equal(h.context.__reconcileScan(snapshotDone),false,'repeated poll while fetch is in flight does not refetch');
  assert.equal(h.context.__reconcileScan(snapshotDone),false);
  assert.equal(fetches,1,'snapshot fallback requests scanResult only once');
  await settle();
  assert.equal(h.context.__scanState().applied,serial);
  assert.equal(h.context.__scanState().results.length,1);
  assert.equal(h.status.text,'Scan complete: 1 plugins discovered: 1 plugin');
  assert.equal(h.pluginScanResultsEl.children.length,1,'fallback handoff renders the existing list');
  assert.equal(h.pluginScanResultsEl.children[0].children[0].textContent,'From Snapshot');
  assert.equal(h.context.__reconcileScan(snapshotDone),false,'applied completed serial is never refetched');
  assert.equal(fetches,1);
  const activeState={active:true,serial:22,completedSerial:serial,status:'Scanning 1 plugin folders...',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  assert.equal(h.context.__reconcileScan(activeState),true,'new active snapshot retires stale discoveries');
  assert.equal(h.context.__reconcileScan(activeState),false,'repeated active snapshot polls stay idempotent');
  assert.equal(h.context.__scanState().results.length,0,'active snapshot retires stale discoveries');
  assert.equal(h.status.text,'Scanning 1 plugin folders...');
  assert.equal(fetches,1,'active snapshot polling never scans or fetches stale results');
  const staleActive={active:true,serial:22,completedSerial:serial,status:'Scanning 1 plugin folders...',error:'',truncated:false};
  const done22State={active:false,serial:22,completedSerial:22,status:'Scan complete: 2 plugins discovered',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  h.setReplies({scanResult:()=>({ok:true,scanState:done22State,plugins:[plugin,{format:'LV2',identifier:'later.lv2',name:'Later',uniqueId:6,isInstrument:true}],truncated:false,error:'',status:done22State.status,completedSerial:22})});
  const snapshot22={active:false,serial:22,completedSerial:22,status:done22State.status,error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  assert.equal(h.context.__reconcileScan(snapshot22),true);
  await settle();
  assert.equal(h.context.__scanState().applied,22);
  assert.equal(h.context.__scanState().results.length,2);
  assert.equal(h.status.text,'Scan complete: 2 plugins discovered: 2 plugins');
  assert.equal(h.context.__reconcileScan(staleActive),false,'stale active snapshot cannot clear newer completed results');
  assert.equal(h.context.__scanState().results.length,2,'completed rows survive stale active snapshot');
  assert.equal(h.notices.length,0);
  // A failed scan start (assigned serial that never completed) also retires stale rows.
  const failedStart={active:false,serial:23,completedSerial:22,status:'Scan failed: could not start discovery worker',error:'',truncated:false,chooserOpen:false,chooserStatus:''};
  assert.equal(h.context.__reconcileScan(failedStart),true,'failed scan start retires stale discoveries');
  assert.equal(h.context.__scanState().results.length,0,'failed scan start leaves no stale rows');
  assert.equal(h.status.text,'Scan failed: could not start discovery worker: 0 plugins','failed scan start status is truthful');
  h.context.__renderScan();
  assert.equal(h.pluginScanResultsEl.children[0].textContent,'Scan failed; no plugins were added to the current results.');
  assert.equal(h.context.__reconcileScan(failedStart),false,'repeated failed scan snapshot stays retired');
 }
 console.log('PASS: Config scan results hand off to Inputs & Plugins once per completion with truthful cancel/error/truncated status, stale-generation replacement and stable repeated renders');
})().catch(error=>{console.error(error);process.exitCode=1;});

// Integrated DEBUG: collapsed Config DEBUG panel and preserved DEBUG CONSOLE
// share one accepted native diagnostics stream. No bridge wrapper, second event
// history, persistence, upload, timer in the Config view, unsafe DOM or raw
// reply/error text reaches state or the DOM.
(async()=>{
 const looper=fs.readFileSync(path.join(root,'resources/native/looper.js'),'utf8');
 const nativeBegin=looper.indexOf('    // NATIVE_DIAGNOSTICS_BEGIN');
 const nativeEnd=looper.indexOf('    // NATIVE_DIAGNOSTICS_END',nativeBegin);
 const debugBegin=looper.indexOf('    // DEBUG_UI_BEGIN');
 const debugEnd=looper.indexOf('    // DEBUG_UI_END',debugBegin);
 assert(nativeBegin>=0&&nativeEnd>nativeBegin&&debugBegin>nativeEnd&&debugEnd>debugBegin,'locate shared native diagnostics and Config DEBUG factories');
 const nativeCode=looper.slice(looper.indexOf('\n',nativeBegin)+1,nativeEnd);
 const factoryCode=looper.slice(looper.indexOf('\n',debugBegin)+1,debugEnd);
 const lib={};
 vm.runInNewContext(nativeCode+'\n'+factoryCode+'\nglobalThis.createNativeDiagnostics=createNativeDiagnostics;globalThis.installNativeDiagnosticsUi=installNativeDiagnosticsUi;globalThis.createDebugUi=createDebugUi;',lib);
 assert.equal(typeof lib.createNativeDiagnostics,'function');
 assert.equal(typeof lib.createDebugUi,'function');
 assert.equal(typeof lib.installNativeDiagnosticsUi,'function');
 // Reconciliation and one-stream guarantees in production source.
 assert(looper.includes("const rpc = window.AionNative?.request;"),'existing production rpc declaration retained for ExportWorkflow breakpoint');
 assert(looper.includes('const nativeDiagnostics = createNativeDiagnostics({rpc, window});'),'one shared controller created for both DEBUG views');
 assert(looper.includes('installNativeDiagnosticsUi({document, window, diagnostics: nativeDiagnostics})'),'legacy DEBUG CONSOLE uses the shared native stream');
 assert(looper.includes('diagnostics: nativeDiagnostics'),'Config DEBUG panel uses the shared native stream');
 assert(looper.includes('host: nativeConfigPanel'),'DEBUG section is appended at the bottom of existing Config');
 assert(looper.includes('nativeDebug.observeSnapshot(reply)')&&looper.includes('nativeDebug.syncLocal()')&&looper.includes('nativeDebug?.observeAudioConfig('),'existing snapshot/audioConfig/local refresh paths feed the Config DEBUG view');
 assert(!looper.includes('debugBridge')&&!looper.includes('observeOutcome'),'no second client-side bridge event stream');
 assert(!looper.includes('Object.freeze({ ...nativeBridge'),'native bridge is never wrapped or replaced');
 for(const forbidden of ['localStorage','sessionStorage','fetch(','XMLHttpRequest','sendBeacon','innerHTML','outerHTML','insertAdjacentHTML','document.write','setInterval','setTimeout','operation:'])
  assert(!factoryCode.includes(forbidden),'Config DEBUG avoids persistence/upload/timers/rpc/unsafe DOM: '+forbidden);
 assert.equal((nativeCode.match(/setInterval\(/g)||[]).length,1,'shared controller owns exactly one poll interval');
 // Stateful fake native diagnostics owner used only to drive the production client.
 const makeBackend=()=>{
  let enabled=false,session=0,nextSeq=1,entries=[],dropped=0;
  const calls=[];
  const text=()=>'AION DIAGNOSTICS enabled='+(enabled?1:0)+' session='+session+' entries='+entries.length+' dropped='+dropped+' capacity=256\n'
   +entries.map(e=>'#'+e.sequence+' t='+e.timestampMs+'ms ['+e.category+'] '+e.text+'\n').join('');
  const add=(category,entryText)=>{
   const entry={sequence:nextSeq++,timestampMs:1000+nextSeq*7,category,text:String(entryText)};
   entries.push(entry);
   if(entries.length>256){entries.shift();dropped++;}
   return entry;
  };
  const state=()=>({ok:true,diagnostics:{enabled,session,capacity:256,maxMessageLength:280,count:entries.length,dropped,
   nextSequence:nextSeq,redacted:true,telemetry:false,entries:entries.map(e=>({...e})),text:text()}});
  const rpc=async request=>{
   calls.push(request);
   if(request.operation!=='diagnostics')return {ok:false,error:'unexpected request'};
   if(request.action==='enable'){
    if(!enabled){enabled=true;session++;entries=[];dropped=0;nextSeq=1;add('system','diagnostics enabled (local-only, redacted, no telemetry)');}
   }else if(request.action==='disable'){
    if(enabled){add('system','diagnostics disabled');enabled=false;}
   }else if(request.action==='clear'){
    entries=[];dropped=0;
   }else if(request.action==='get'||request.action==='status'){
   }else return {ok:false,error:'Unknown diagnostics action'};
   if(request.action==='status'){const full=state().diagnostics;delete full.entries;delete full.text;return {ok:true,diagnostics:full};}
   return state();
  };
  return {rpc,calls,add,get enabled(){return enabled;},get entries(){return entries;},get dropped(){return dropped;},get session(){return session;}};
 };
 const makeWindow=({clipboard=null}={})=>{
  const intervals=new Map(),listeners={};let next=1;
  const win={navigator:{clipboard},
   setInterval:(fn,ms)=>{const id=next++;intervals.set(id,{fn,ms});return id;},
   clearInterval:id=>{intervals.delete(id);},
   addEventListener:(type,fn)=>{(listeners[type]??=[]).push(fn);}};
  return {win,intervals,firePagehide:()=>{for(const fn of listeners.pagehide||[])fn();}};
 };
 const makeElement=(docRef,tag,focusCounter)=>{
  const classes=new Set();
  const el={tagName:String(tag).toUpperCase(),children:[],parentNode:null,style:{},dataset:{},attrs:{},listeners:{},
   id:'',className:'',textContent:'',value:'',checked:false,hidden:false,disabled:false,open:false,readOnly:false,tabIndex:0,selected:false,scrollTop:0,scrollHeight:0,
   get firstChild(){return this.children[0]||null;},
   get childElementCount(){return this.children.length;},
   append(...nodes){for(const node of nodes){if(node&&typeof node==='object'){node.parentNode=this;this.children.push(node);}}},
   appendChild(node){if(node&&typeof node==='object'){node.parentNode=this;this.children.push(node);}return node;},
   removeChild(node){const i=this.children.indexOf(node);if(i>=0){this.children.splice(i,1);node.parentNode=null;}return node;},
   replaceChildren(...nodes){this.children=[];for(const node of nodes){if(node&&typeof node==='object'){node.parentNode=this;this.children.push(node);}}},
   setAttribute(name,value){this.attrs[name]=String(value);},
   getAttribute(name){return Object.prototype.hasOwnProperty.call(this.attrs,name)?this.attrs[name]:null;},
   addEventListener(type,fn){(this.listeners[type]??=[]).push(fn);},
   dispatch(type,event={}){for(const fn of this.listeners[type]||[])fn(event);},
   select(){this.selected=true;},
   focus(){focusCounter.count++;},
   classList:{add:name=>classes.add(name),remove:name=>classes.delete(name),contains:name=>classes.has(name),
    toggle(name,force){if(force===undefined){if(classes.has(name))classes.delete(name);else classes.add(name);}else if(force)classes.add(name);else classes.delete(name);}}};
  Object.defineProperty(el,'innerHTML',{set(){throw Error('unsafe innerHTML assignment');}});
  Object.defineProperty(el,'outerHTML',{set(){throw Error('unsafe outerHTML assignment');}});
  return el;
 };
 const makeFixture=({clipboard=null}={})=>{
  const backend=makeBackend();
  const {win,intervals,firePagehide}=makeWindow({clipboard});
  const controller=lib.createNativeDiagnostics({rpc:backend.rpc,window:win});
  const focusCounter={count:0};
  const host=makeElement({},'div',focusCounter);
  const doc={activeElement:null,createElement:tag=>makeElement(doc,tag,focusCounter),execCommand:()=>false};
  let time=1000000;
  const local={busy:false,errorPresent:false};
  const ui=lib.createDebugUi({document:doc,window:win,host,readLocalStatus:()=>local,diagnostics:controller,now:()=>time});
  const settle=async()=>{for(let i=0;i<8;++i)await Promise.resolve();};
  return {ui,controller,backend,win,intervals,firePagehide,host,root:host.children[0],doc,local,settle,
   setTime:value=>{time=value;},getTime:()=>time,focusCounter,el:ui.elements};
 };

 // 1. Collapsed initially; no report/event DOM until opened; no focus stealing;
 // unavailable state is explicit and native stream metadata is shown.
 {
  const f=makeFixture();
  await f.controller.refresh();await f.settle();
  assert.equal(f.host.children.length,1,'one DEBUG section created');
  assert.equal(f.root.tagName,'DETAILS','DEBUG section uses collapsed details element');
  assert.equal(f.root.id,'native-debug-section');
  assert.equal(f.root.open,false,'DEBUG starts collapsed');
  assert.equal(f.el.summary.textContent,'DEBUG');
  assert.equal(f.el.verboseCheck.checked,false,'verbose opt-in starts off');
  assert.equal(f.el.report.textContent,'');
  assert.equal(f.el.events.children.length,0);
  assert.equal(f.el.fallback.hidden,true);
  f.ui.observeSnapshot({audioReady:true,sampleRate:48000,tracks:[],masterRecordState:'idle',pluginScan:{active:false},exportBusy:false,reaperExportBusy:false,reaperExportState:'idle'});
  assert.equal(f.el.report.textContent,'','collapsed section does not build/update report DOM');
  assert.equal(f.focusCounter.count,0);
  f.root.open=true;f.root.dispatch('toggle');await f.settle();
  const report=f.el.report.textContent;
  assert(report.includes('AION LOCAL DIAGNOSTICS'));
  assert(report.includes('VERBOSE: OFF'));
  assert(report.includes('DIAGNOSTICS STREAM: OFF | SESSION 0 | ENTRIES 0/256 | DROPPED 0'));
  assert(report.includes('LAST ERROR: NONE'));
  assert(report.includes('EVENT HISTORY: OFF 0/100'));
  for(const line of ['RUNTIME BACKEND: UNKNOWN','DEVICE OPEN: UNKNOWN','ACTUAL SAMPLE RATE: UNKNOWN','ACTUAL BUFFER: UNKNOWN',
   'REQUESTED SAMPLE RATE: UNKNOWN','REQUESTED BUFFER: UNKNOWN','ENGINE READY: YES','MASTER RECORDING: IDLE','PLUGIN SCAN: IDLE | CHOOSER UNKNOWN | ERROR UNKNOWN | TRUNCATED UNKNOWN','WAV EXPORT: IDLE','REAPER EXPORT: IDLE'])
   assert(report.includes(line),'unavailable/default state explicit: '+line);
  assert.equal(f.focusCounter.count,0,'opening DEBUG never steals focus');
 }

 // 2. Requested vs actual device data, never inferring actual buffer from setup;
 // unavailable/unknown/stale values are explicit and raw fields never leak.
 {
  const f=makeFixture();f.root.open=true;f.root.dispatch('toggle');await f.settle();
  f.ui.observeAudioConfig({standalone:true,asioEnabled:true,currentType:'ASIO',deviceOpen:true,currentRate:48000,currentBufferSize:256,
   setup:{sampleRate:44100,bufferSize:512},status:'SECRET_STATUS',outputDeviceName:'SECRET_OUTPUT',inputDeviceName:'SECRET_INPUT',
   projectName:'SECRET_PROJECT',pluginName:'SECRET_PLUGIN'});
  f.ui.observeSnapshot({audioReady:true,sampleRate:48000,syncMode:2,syncBpm:120,syncBars:4,syncNum:3,syncDen:4,
   tracks:[{state:'playing',name:'SECRET_TRACK'},{state:'stopped',name:'SECRET_TRACK_2'}],hostTransport:{available:true,project:'SECRET_HOST'},
   masterRecordState:'recording',masterRecordSeconds:12.345,masterRecordBusy:true,masterRecordSaveOutcome:1,pluginScan:{active:true,chooserOpen:false,error:'SECRET_SCAN',truncated:true},
   exportBusy:true,exportStatus:'Saving WAV',reaperExportBusy:true,reaperExportState:'writing',rejected:false,poolFull:true,audioReset:false,loadBusy:false});
  let report=f.ui.getReport();
  for(const expected of [
   'RUNTIME BACKEND: STANDALONE','DRIVER TYPE: ASIO','ASIO BUILD: YES','DEVICE OPEN: YES','ENGINE READY: YES',
   'ACTUAL SAMPLE RATE: 48000 Hz','ENGINE SAMPLE RATE: 48000 Hz','ACTUAL BUFFER: 256 samples',
   'REQUESTED SAMPLE RATE: 44100 Hz','REQUESTED BUFFER: 512 samples',
   'TRANSPORT: ACTIVE','TRACK STATES: playing=1, stopped=1','SYNC: MODE DYNAMIC | BPM 120 | BARS 4 | SIG 3/4','HOST TRANSPORT: YES',
   'MASTER RECORDING: RECORDING','MASTER RECORD SECONDS: 12.35 s','MASTER RECORD BUSY: YES','MASTER SAVE OUTCOME: SAVING',
   'MASTER SAVE BUSY: UNKNOWN','MASTER LOCAL FINALIZED: UNKNOWN','MASTER LOCAL TAKE: UNKNOWN',
   'PLUGIN SCAN: ACTIVE | CHOOSER NO | ERROR YES | TRUNCATED YES',
   'WAV EXPORT: BUSY | BUSY YES','REAPER EXPORT: WRITING | BUSY YES',
   'ENGINE STATUS: REJECTED NO | POOL FULL YES | AUDIO RESET NO | LOAD BUSY NO'])assert(report.includes(expected),'DEBUG report shows '+expected);
  assert(!report.includes('SECRET'),'raw status/error/device/plugin/project/track names never enter report');
  f.ui.observeAudioConfig({standalone:true,asioEnabled:false,currentType:'ALSA',deviceOpen:false,setup:{sampleRate:44100,bufferSize:512}});
  report=f.ui.getReport();
  assert(report.includes('DEVICE OPEN: NO'));
  assert(report.includes('ACTUAL SAMPLE RATE: UNAVAILABLE')&&report.includes('ACTUAL BUFFER: UNAVAILABLE'));
  assert(report.includes('REQUESTED SAMPLE RATE: 44100 Hz')&&report.includes('REQUESTED BUFFER: 512 samples'));
  assert(!report.includes('ACTUAL BUFFER: 512')&&!report.includes('ACTUAL SAMPLE RATE: 44100'),'closed device never infers actual rate/buffer');
  f.ui.observeAudioConfig({standalone:true,deviceOpen:true,currentRate:48000,setup:{sampleRate:44100,bufferSize:512}});
  report=f.ui.getReport();
  assert(report.includes('ACTUAL SAMPLE RATE: 48000 Hz'));
  assert(report.includes('ACTUAL BUFFER: UNKNOWN'),'missing actual buffer stays unknown');
  assert(!report.includes('ACTUAL BUFFER: 512'));
  f.ui.observeAudioConfigFailure();
  report=f.ui.getReport();
  assert(report.includes('CONFIG: STALE'));
  assert(report.includes('ACTUAL SAMPLE RATE: 48000 Hz (STALE)')&&report.includes('REQUESTED BUFFER: 512 samples (STALE)'));
  f.ui.observeSnapshotFailure();
  report=f.ui.getReport();
  assert(report.includes('SNAPSHOT: STALE'));
  assert(report.includes('ENGINE READY: YES (STALE)')&&report.includes('ENGINE SAMPLE RATE: 48000 Hz (STALE)'));
  f.ui.observeAudioConfig({standalone:true,currentType:'SECRET_DRIVER',deviceOpen:true,currentRate:48000,currentBufferSize:128,setup:{sampleRate:48000,bufferSize:128}});
  f.ui.observeSnapshot({audioReady:true,sampleRate:48000,tracks:[{state:'SECRET_STATE'}],
   masterRecordState:'SECRET_MASTER',exportBusy:false,exportStatus:'SECRET_WAV_STATUS',reaperExportBusy:false,reaperExportState:'SECRET_RPP',
   pluginScan:{active:'SECRET_SCAN',chooserOpen:false,error:'SECRET_SCAN_ERR',truncated:false}});
  report=f.ui.getReport();
  assert(report.includes('DRIVER TYPE: OTHER')&&report.includes('TRACK STATES: other=1'));
  assert(report.includes('MASTER RECORDING: OTHER')&&report.includes('WAV EXPORT: OTHER')&&report.includes('REAPER EXPORT: OTHER'));
  assert(report.includes('PLUGIN SCAN: UNKNOWN | CHOOSER NO | ERROR YES | TRUNCATED NO'));
  assert(!report.includes('SECRET'));
  const empty=makeFixture();empty.root.open=true;empty.root.dispatch('toggle');await empty.settle();
  let emptyReport=empty.ui.getReport();
  assert(emptyReport.includes('SNAPSHOT: UNAVAILABLE | CONFIG: UNAVAILABLE'));
  assert(emptyReport.includes('ACTUAL SAMPLE RATE: UNKNOWN')&&emptyReport.includes('ACTUAL BUFFER: UNKNOWN'));
  empty.ui.observeAudioConfigFailure();
  emptyReport=empty.ui.getReport();
  assert(emptyReport.includes('CONFIG: STALE (no data)'));
  const aged=makeFixture();aged.root.open=true;aged.root.dispatch('toggle');await aged.settle();
  aged.ui.observeAudioConfig({standalone:true,deviceOpen:true,currentRate:48000,currentBufferSize:192,setup:{sampleRate:48000,bufferSize:192}});
  aged.ui.observeSnapshot({audioReady:true,sampleRate:48000,tracks:[{state:'stopped'}],masterRecordState:'idle',pluginScan:{active:false},exportBusy:false,reaperExportBusy:false,reaperExportState:'idle'});
  aged.setTime(aged.getTime()+20000);
  const agedReport=aged.ui.getReport();
  assert(agedReport.includes('SNAPSHOT: STALE')&&agedReport.includes('CONFIG: STALE'));
  assert(agedReport.includes('ACTUAL BUFFER: 192 samples (STALE)')&&agedReport.includes('ENGINE READY: YES (STALE)'));
  const plugin=makeFixture();plugin.root.open=true;plugin.root.dispatch('toggle');await plugin.settle();
  plugin.ui.observeAudioConfig({standalone:false});
  assert(plugin.ui.getReport().includes('RUNTIME BACKEND: NON-STANDALONE'));
  const refused=makeFixture();refused.root.open=true;refused.root.dispatch('toggle');await refused.settle();
  refused.ui.observeAudioConfig(null,false);
  let refusedReport=refused.ui.getReport();
  assert(refusedReport.includes('CONFIG: STALE (no data)')&&refusedReport.includes('RUNTIME BACKEND: UNKNOWN')&&refusedReport.includes('ACTUAL BUFFER: UNKNOWN'));
  refused.ui.observeAudioConfig({standalone:true,deviceOpen:true,currentRate:48000,currentBufferSize:64,setup:{sampleRate:48000,bufferSize:64}});
  refused.ui.observeAudioConfigFailure();
  refusedReport=refused.ui.getReport();
  assert(refusedReport.includes('CONFIG: STALE')&&refusedReport.includes('ACTUAL BUFFER: 64 samples (STALE)'));
 }

 // 3. Verbose opt-in is the native stream; one shared poll; native error line;
 // bounded event history; clear/local sync; disable and pagehide stop polling.
 {
  const f=makeFixture();f.root.open=true;f.root.dispatch('toggle');await f.settle();
  assert.equal(f.intervals.size,0,'disabled diagnostics adds no poll loop');
  f.el.verboseCheck.checked=true;f.el.verboseCheck.dispatch('change');await f.settle();
  assert.equal(f.backend.enabled,true,'Config VERBOSE enables the native diagnostics stream');
  assert.equal(f.el.verboseCheck.checked,true);
  assert.equal(f.intervals.size,1,'exactly one shared 500ms poll interval runs while enabled');
  assert.equal([...f.intervals.values()][0].ms,500);
  assert.equal(f.el.events.children.length,1,'native enable entry is mirrored once');
  assert(f.el.events.children[0].textContent.includes('[system] #1 diagnostics enabled (local-only, redacted, no telemetry)'));
  assert(!f.ui.getReport().includes('SYSTEM VERBOSE ON'),'no synthetic local verbose event');
  let report=f.ui.getReport();
  assert(report.includes('VERBOSE: ON'));
  assert(report.includes('DIAGNOSTICS STREAM: ON | SESSION 1 | ENTRIES 1/256 | DROPPED 0'));
  assert(report.includes('EVENT HISTORY: ON 1/100'));
  // Native error entry with redacted private path becomes the sanitized error line.
  const err=f.backend.add('error','request rejected operation=diagnosticsRedactionProbe action=<path> error=<redacted>');
  await f.controller.refresh();await f.settle();
  report=f.ui.getReport();
  assert(report.includes('LAST ERROR: #'+err.sequence+' t='+err.timestampMs+'ms request rejected operation=diagnosticsRedactionProbe action=<path> error=<redacted>'),'native error line shown');
  assert(report.includes('[t='+err.timestampMs+'ms] [error] #'+err.sequence+' request rejected'),'native error event shown');
  assert.equal(f.el.events.children.length,2);
  assert(f.el.events.children[1].textContent.includes('[error] #'+err.sequence));
  const firstNode=f.el.events.children[0];
  await f.controller.refresh();await f.settle();
  assert.strictEqual(f.el.events.children[0],firstNode,'unchanged native stream does not rebuild event DOM');
  // Native ring/history bounds: at most 100 displayed/reported events, no duplicates.
  for(let i=0;i<300;++i)f.backend.add('timing','request timing operation=loop ok=1 duration='+i.toFixed(3)+'ms');
  await f.controller.refresh();await f.settle();
  report=f.ui.getReport();
  assert(report.includes('ENTRIES 256/256 | DROPPED '+(f.backend.dropped)),'native stream capacity and exact dropped count shown');
  assert(report.includes('EVENT HISTORY: ON 100/100'));
  assert.equal(f.el.events.children.length,100,'Config event DOM is bounded');
  const lines=report.split('\n').filter(line=>/^\[t=\d+ms\] \[(system|recording|routing|fx|preset|error|timing|command)\] #\d+ /.test(line));
  assert.equal(lines.length,100,'report event history is bounded');
  assert(lines.at(-1).includes('duration=299.000ms'),'newest native entry retained');
  assert(!lines.some(line=>line.includes('#1 ')),'oldest entry evicted');
  const seqs=[...f.el.events.children.map(n=>/#(\d+)/.exec(n.textContent)[1])];
  assert.equal(new Set(seqs).size,seqs.length,'event DOM has no duplicate sequences');
  // Local busy/error sync changes status only and does not inject local events.
  f.local.busy=true;f.local.errorPresent=true;
  assert.equal(f.ui.syncLocal(),true,'local busy/error transition syncs');
  assert.equal(f.ui.syncLocal(),false,'unchanged local status does not re-render');
  report=f.ui.getReport();
  assert(report.includes('COMMAND BUSY: YES')&&report.includes('LOCAL ERROR: YES'));
  assert.equal(f.el.events.children.length,100,'local status sync adds no stream entries');
  f.local.busy=false;f.local.errorPresent=false;assert.equal(f.ui.syncLocal(),true);
  // Clear deletes authoritative native entries and clears the view immediately.
  f.ui.clear();await f.settle();
  assert(f.backend.calls.some(call=>call.operation==='diagnostics'&&call.action==='clear'),'Config CLEAR reaches the native stream');
  assert.equal(f.el.events.children.length,0);
  assert.equal(f.el.actionStatus.textContent,'CLEARED');
  report=f.ui.getReport();
  assert(report.includes('LAST ERROR: NONE')&&report.includes('EVENT HISTORY: ON 0/100'));
  // Disable stops the shared poll and retains no running interval.
  f.el.verboseCheck.checked=false;f.el.verboseCheck.dispatch('change');await f.settle();
  assert.equal(f.backend.enabled,false,'Config VERBOSE disables native diagnostics');
  assert.equal(f.el.verboseCheck.checked,false);
  assert.equal(f.intervals.size,0,'disabled diagnostics stops the shared poll');
  report=f.ui.getReport();
  assert(report.includes('VERBOSE: OFF')&&report.includes('DIAGNOSTICS STREAM: OFF'));
  // pagehide disposal cancels any poll/controller work.
  f.el.verboseCheck.checked=true;f.el.verboseCheck.dispatch('change');await f.settle();
  assert.equal(f.intervals.size,1);
  f.firePagehide();
  assert.equal(f.intervals.size,0,'pagehide stops the shared diagnostics poll');
  assert.equal(f.controller.getState().enabled,true,'disposed controller does not mutate state after pagehide');
 }

 // 4. Copy report includes the native stream/error line; clipboard failure uses
 // a read-only selectable fallback; stale copy/clear races cannot mutate status.
 {
  let copied=null;
  const clipboard={writeText:async value=>{copied=String(value);}};
  const f=makeFixture({clipboard});
  f.root.open=true;f.root.dispatch('toggle');await f.settle();
  f.el.verboseCheck.checked=true;f.el.verboseCheck.dispatch('change');await f.settle();
  const err=f.backend.add('error','request rejected operation=loop action=play error=<redacted>');
  await f.controller.refresh();await f.settle();
  await f.ui.copyReport();
  assert(copied&&copied.includes('AION LOCAL DIAGNOSTICS')&&copied.includes('DIAGNOSTICS STREAM: ON'));
  assert(copied.includes('LAST ERROR: #'+err.sequence+' '),'copied report includes native error line');
  assert(copied.includes('[error] #'+err.sequence+' request rejected'),'copied report includes native event history');
  assert.equal(f.el.actionStatus.textContent,'COPIED');
  assert.equal(f.el.fallback.hidden,true);
  assert.equal(f.focusCounter.count,0,'copy never calls focus() itself');
  let selectCount=0;f.el.fallback.select=function(){this.selected=true;++selectCount;};
  f.win.navigator.clipboard={writeText:async()=>{throw Error('SECRET_CLIPBOARD C:/private');}};
  f.doc.execCommand=()=>false;
  await f.ui.copyReport();
  assert.equal(f.el.fallback.hidden,false,'clipboard failure reveals manual copy fallback');
  assert(f.el.fallback.value.includes('AION LOCAL DIAGNOSTICS')&&f.el.fallback.value.includes('LAST ERROR: #'+err.sequence));
  assert.equal(f.el.actionStatus.textContent,'COPY FAILED - REPORT SHOWN BELOW');
  assert.equal(f.el.fallback.readOnly,true);
  assert.equal(selectCount,1,'fallback text is selected for manual copy');
  assert(!f.el.actionStatus.textContent.includes('SECRET')&&!f.el.fallback.value.includes('SECRET'));
  f.doc.execCommand=()=>true;
  await f.ui.copyReport();
  assert.equal(f.el.actionStatus.textContent,'COPIED (FALLBACK)');
  assert.equal(f.el.fallback.hidden,false);
  f.win.navigator.clipboard=null;f.doc.execCommand=()=>false;
  await f.ui.copyReport();
  assert.equal(f.el.fallback.hidden,false);
  assert.equal(f.el.actionStatus.textContent,'COPY FAILED - REPORT SHOWN BELOW');
  // Slow stale clipboard rejection after a newer copy succeeded cannot reopen
  // fallback, select text or overwrite the newer status.
  let rejectOld=null,copyCalls=0;
  f.win.navigator.clipboard={writeText:value=>{++copyCalls;return copyCalls===1?new Promise((resolve,reject)=>{rejectOld=reject;}):Promise.resolve();}};
  f.doc.execCommand=()=>false;
  const selectsBefore=selectCount;
  const oldCopy=f.ui.copyReport();
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(copyCalls,1,'older copy reached clipboard before newer copy');
  const newCopy=f.ui.copyReport();
  await newCopy;
  assert.equal(f.el.actionStatus.textContent,'COPIED');
  assert.equal(f.el.fallback.hidden,true);
  rejectOld(new Error('SECRET_STALE_CLIPBOARD'));
  await oldCopy;
  assert.equal(f.el.actionStatus.textContent,'COPIED','stale clipboard rejection preserves newer success status');
  assert.equal(f.el.fallback.hidden,true,'stale rejection never reopens manual fallback');
  assert.equal(f.el.fallback.value,'','stale rejection leaves cleared fallback text unchanged');
  assert.equal(selectCount,selectsBefore,'stale rejection never selects manual fallback');
  assert(!f.el.fallback.value.includes('SECRET')&&!f.el.actionStatus.textContent.includes('SECRET'));
  // Clear invalidates an in-flight copy so it cannot update status later.
  f.ui.clear();await f.settle();
  assert.equal(f.el.actionStatus.textContent,'CLEARED');
  assert.equal(f.el.fallback.hidden,true);
  let resolveLate=null;
  f.win.navigator.clipboard={writeText:()=>new Promise(resolve=>{resolveLate=resolve;})};
  const pending=f.ui.copyReport();
  await new Promise(resolve=>setImmediate(resolve));
  assert(resolveLate,'in-flight copy reached clipboard');
  f.ui.clear();
  resolveLate();
  await pending;
  assert.equal(f.el.actionStatus.textContent,'CLEARED','clear invalidates an older in-flight copy result');
  assert.equal(f.el.fallback.hidden,true);
  assert.equal(f.focusCounter.count,0,'copy/fallback never calls focus() itself');
 }

 // 5. Keyboard isolation: DEBUG descendants never reach global performance
 // shortcuts (Space STOP ALL/Ctrl+Z), while native control default activation
 // and outside shortcuts remain intact.
 {
  const controls={window:{}};
  vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),controls);
  const actions=[];
  const keyboard=new controls.window.AionPerformance({track:()=>null,stop(){actions.push('stop');},history(){actions.push('history');}});
  const f=makeFixture();f.root.open=true;f.root.dispatch('toggle');await f.settle();
  const sendFrom=(target,key,code,extra={})=>{
   const event={key,code,altKey:false,ctrlKey:false,metaKey:false,shiftKey:false,target,propagationStopped:false,defaultPrevented:false,
    preventDefault(){this.defaultPrevented=true;},stopPropagation(){this.propagationStopped=true;}};
   Object.assign(event,extra);
   for(let node=target;node;node=node.parentNode){
    for(const fn of node.listeners?.keydown||[])fn(event);
    if(event.propagationStopped)break;
   }
   if(!event.propagationStopped)keyboard.down(event);
   return event;
  };
  for(const target of [f.el.summary,f.el.verboseCheck,f.el.clearButton,f.el.copyButton,f.el.report,f.el.fallback]){
   const event=sendFrom(target,' ','Space');
   assert.equal(event.propagationStopped,true,'DEBUG keydown stops propagation from '+target.tagName);
   assert.equal(event.defaultPrevented,false,'Space default control activation is not suppressed');
   assert.equal(actions.length,0,'Space inside DEBUG never dispatches STOP ALL');
   const undo=sendFrom(target,'z','KeyZ',{ctrlKey:true});
   assert.equal(undo.propagationStopped,true,'Ctrl+Z inside DEBUG stops propagation from '+target.tagName);
   assert.equal(undo.defaultPrevented,false);
   assert.equal(actions.length,0,'Ctrl+Z inside DEBUG never dispatches loop history');
  }
  assert(f.el.root.listeners.keydown&&f.el.root.listeners.keydown.length===1,'scoped DEBUG keydown guard installed once');
  const outside=sendFrom({tagName:'BODY',type:'',isContentEditable:false},' ','Space');
  assert.equal(outside.propagationStopped,false);
  assert.deepEqual(actions,['stop'],'Space outside DEBUG still dispatches STOP ALL');
  const outsideUndo=sendFrom({tagName:'BODY',type:'',isContentEditable:false},'z','KeyZ',{ctrlKey:true});
  assert.equal(outsideUndo.defaultPrevented,true);
  assert.deepEqual(actions,['stop','history'],'Ctrl+Z outside DEBUG still dispatches history');
 }

 // 6. Preserved DEBUG CONSOLE and Config DEBUG share the same controller/stream,
 // one poll, redacted copy, clear, keyboard guard and stale/invalid reply safety.
 {
  const backend=makeBackend();
  let copied=null;
  const {win,intervals}=makeWindow({clipboard:{writeText:async value=>{copied=String(value);}}});
  const focusCounter={count:0};
  const elements={};
  for(const id of ['mod-debug','debug-status','debug-log'])elements[id]=makeElement({},'div',focusCounter);
  const buttons=[];
  for(const text of ['[ ENABLE VERBOSE DEBUG ]','SNAPSHOT','CLEAR LOG','COPY LOG','SAVE LOG']){
   const b=makeElement({},'button',focusCounter);b.textContent=text;buttons.push(b);
  }
  elements['mod-debug'].querySelectorAll=selector=>selector==='.std-btn-grid button'?buttons:[];
  elements['mod-debug'].addEventListener=elements['mod-debug'].addEventListener.bind(elements['mod-debug']);
  elements['debug-toggle-btn']=buttons[0];
  const created=[];
  const doc={activeElement:null,getElementById:id=>elements[id]||null,createElement:tag=>{const e=makeElement(doc,tag,focusCounter);created.push(e);return e;},
   execCommand:()=>false,body:null};
  doc.body=makeElement(doc,'body',focusCounter);
  const controller=lib.createNativeDiagnostics({rpc:backend.rpc,window:win});
  const legacy=lib.installNativeDiagnosticsUi({document:doc,window:win,diagnostics:controller});
  await controller.refresh();await new Promise(r=>setImmediate(r));
  assert.equal(elements['debug-status'].textContent,'[OFF]');
  assert.equal(elements['debug-log'].children.length,0);
  // Enable from the legacy DEBUG CONSOLE.
  buttons[0].dispatch('click',{});await new Promise(r=>setImmediate(r));await new Promise(r=>setImmediate(r));
  assert.equal(elements['debug-status'].textContent,'[ON]');
  assert.equal(buttons[0].textContent,'[ DISABLE VERBOSE DEBUG ]');
  assert.equal(intervals.size,1,'legacy enable starts one shared poll');
  assert.equal(elements['debug-log'].children.length,1);
  assert(elements['debug-log'].children[0].children[1].textContent.includes('[native:system] #1 diagnostics enabled'));
  const err=backend.add('error','request rejected operation=diagnosticsRedactionProbe action=<path> error=<redacted>');
  const poll=[...intervals.values()][0].fn;
  await poll();await new Promise(r=>setImmediate(r));await new Promise(r=>setImmediate(r));
  const logText=elements['debug-log'].children.map(row=>row.children[1].textContent).join('\n');
  assert(logText.includes('[native:error] #'+err.sequence)&&logText.includes('<path>'),'legacy log mirrors redacted native error');
  assert(!logText.includes('jorge')&&!logText.includes('voice.wav'));
  const seqs=[...logText.matchAll(/#(\d+)/g)].map(m=>m[1]);
  assert.equal(new Set(seqs).size,seqs.length,'legacy log has no duplicate sequences after repeated poll');
  const firstLogNode=elements['debug-log'].children[0];
  await poll();await new Promise(r=>setImmediate(r));
  assert.strictEqual(elements['debug-log'].children[0],firstLogNode,'unchanged poll does not rebuild legacy log');
  // Config panel attaches to the same stream without adding another interval.
  const host=makeElement({},'div',focusCounter);
  const configUi=lib.createDebugUi({document:doc,window:win,host,readLocalStatus:()=>({busy:false,errorPresent:false}),diagnostics:controller});
  await new Promise(r=>setImmediate(r));
  assert.equal(configUi.elements.verboseCheck.checked,true,'Config verbose mirrors shared native state');
  assert.equal(intervals.size,1,'two DEBUG views still share one poll');
  configUi.elements.root.open=true;configUi.elements.root.dispatch('toggle');await new Promise(r=>setImmediate(r));
  assert(configUi.elements.report.textContent.includes('LAST ERROR: #'+err.sequence));
  // Legacy copy uses redacted native entries and the same safe copy path.
  buttons[3].dispatch('click',{});await new Promise(r=>setImmediate(r));await new Promise(r=>setImmediate(r));
  assert(copied&&copied.includes('[native:error] #'+err.sequence)&&copied.includes('<path>'));
  assert(!copied.includes('jorge')&&!copied.includes('voice.wav'));
  assert.equal(win.AionDiagnosticsUi.lastCopyText(),copied);
  assert(win.AionDiagnosticsUi.state().lines,2);
  // Legacy clear reaches native and empties both views.
  buttons[2].dispatch('click',{});await new Promise(r=>setImmediate(r));await new Promise(r=>setImmediate(r));
  assert(backend.calls.some(call=>call.operation==='diagnostics'&&call.action==='clear'));
  assert.equal(elements['debug-log'].children.length,0);
  assert.equal(configUi.elements.events.children.length,0);
  // Legacy keyboard guard stops propagation without preventing default.
  let hostKeydown=null;elements['mod-debug'].listeners.keydown?.forEach(fn=>fn({stopPropagation(){hostKeydown=true;},preventDefault(){throw Error('must not prevent default');}}));
  assert.equal(hostKeydown,true,'legacy DEBUG root installs keydown stopPropagation guard');
  // Disable from Config checkbox stops poll and updates legacy indicator.
  configUi.elements.verboseCheck.checked=false;configUi.elements.verboseCheck.dispatch('change');
  await new Promise(r=>setImmediate(r));await new Promise(r=>setImmediate(r));
  assert.equal(elements['debug-status'].textContent,'[OFF]');
  assert.equal(buttons[0].textContent,'[ ENABLE VERBOSE DEBUG ]');
  assert.equal(intervals.size,0,'disabling through either DEBUG view stops the shared poll');
 }
 // 7. Controller robustness: malformed/error replies and synchronous throws do
 // not mutate state or escape; notifications occur only for changed streams.
 {
  const calls=[];
  let reply={ok:true,diagnostics:{enabled:false,session:0,count:0,dropped:0,capacity:256,maxMessageLength:280,nextSequence:0,entries:[],text:''}};
  const {win,intervals}=makeWindow();
  const controller=lib.createNativeDiagnostics({rpc:request=>{calls.push(request);if(reply==='throw')throw Error('SECRET_SYNC');return reply;},window:win});
  let changes=0;const unsubscribe=controller.subscribe(()=>{changes++;});
  await controller.refresh();assert.equal(changes,1,'first loaded state notifies once');
  await controller.refresh();assert.equal(changes,1,'identical stream does not notify');
  reply={ok:false,error:'SECRET_REJECT'};await controller.refresh();assert.equal(changes,1,'rejected reply leaves state unchanged');
  reply={ok:true,diagnostics:{enabled:'SECRET',entries:'SECRET',session:'bad'}};await controller.refresh();
  assert.equal(controller.getState().loaded,true,'malformed payload fields sanitized, not raw');
  assert.equal(controller.getState().enabled,false,'non-boolean enabled never treated true');
  assert.equal(controller.getState().entries.length,0);
  assert.equal(changes,2);
  reply='throw';await controller.refresh();assert.equal(changes,2,'synchronous bridge throw leaves state unchanged');
  unsubscribe();
  reply={ok:true,diagnostics:{enabled:true,session:1,count:1,dropped:0,capacity:256,maxMessageLength:280,nextSequence:2,entries:[{sequence:1,timestampMs:1,category:'SECRET_CAT',text:'safe'}],text:''}};
  await controller.refresh();
  assert.equal(controller.getState().entries[0].category,'system','unknown category falls back to fixed category');
  assert.equal(intervals.size,1,'enabled state starts one poll');
  controller.dispose();assert.equal(intervals.size,0,'dispose clears poll');
 }
 console.log('PASS: collapsed Config DEBUG panel and DEBUG CONSOLE share one bounded redacted native diagnostics stream with requested-vs-actual/stale device fields, sanitized native error line, opt-in single poll, keyboard isolation, copy fallback races and clear/dispose handling');
})().catch(error=>{console.error(error);process.exitCode=1;});
