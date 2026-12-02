// SPDX-License-Identifier: AGPL-3.0-only
// Unchanged-JS controller contract for the original loop FULL PRESET selector.
// The selector owns presentation intent only: one admission per gesture, exact
// request/target/generation evidence, and a label that cannot outlive the
// settings audio actually adopted. Native DSP/ownership is covered by the
// Processor/CLI tests.
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict'),path=require('node:path');
const root=path.resolve(__dirname,'..');
const scope={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/signal-chain.js'),'utf8'),scope);
const Model=scope.window.AionFullPresetModel;assert.equal(typeof Model,'function','full preset model exported');
const names=['Init / Clean','Voice (Lead)','Drums (Punch)','Bass (Solid)','Guitar (Acoustic)','Guitar (Rock)','Guitar (Psychedelic)','Guitar (Noise)','Style: Dub','Style: Noise Rock','Lo-Fi Tape','Ambient Wash','Ambient Pad','Electronic Pulse','Cinematic Score','Drone (Deep Space)','Exp Glitch Texture','Style: Experimental','Style: Rock','Master (Glue)','Voice (Radio)'];
const unavailable=new Set(['Guitar (Noise)','Ambient Wash','Drone (Deep Space)']);
const catalog=names.map(name=>unavailable.has(name)
 ?{name,available:false,status:'needsDecision',reason:'legacy Machine feedback/warp/highCut have no approved native plate translation'}
 :{name,available:true,status:'ready',reason:''});
const settings=(tag,chain='QCATFODBVKZG')=>({signalChain:chain,equalizer:{enabled:tag==='preset',values:[tag]},compressor:{enabled:false,values:[0]},
 drives:{},delay:{enabled:false,values:[0]},reverb:{enabled:false,values:[0]},dusk:{enabled:false,values:[0]},
 zigZ:{enabled:false,values:[0]},griz:{enabled:false,values:[0]},arp:{enabled:false,values:[0],seed:1,bpm:120,voicing:'original'}});
const presetSettings=settings('preset','CQBATFODVKZG');
const otherSettings=settings('other');
const snapshot=patch=>({generation:3,audioReady:true,sampleRate:48000,
 tracks:[{clearEpoch:4,...presetSettings},{clearEpoch:9,...otherSettings}],
 fullPresets:catalog,fullPresetPending:false,fullPresetRequest:0,fullPresetTarget:0,fullPresetGeneration:0,
 fullPresetTerminal:{present:false,request:0,target:0,generation:0,status:'idle',accepted:false,audioReady:false,callbackSerial:0},
 ...patch});
let time=1000;const model=new Model({now:()=>time});

// Native catalog order/names/availability, with the three needs-decision entries
// unavailable and their exact native reason attached.
const options=model.catalog(snapshot());
assert.equal(options.length,21,'native 21-entry order');
assert.deepEqual(options.map(o=>o.value),names,'names/order unchanged');
assert.equal(options.filter(o=>o.disabled).length,3,'three unavailable Machine entries');
assert.equal(options.filter(o=>o.disabled).map(o=>o.value).join(','),'Guitar (Noise),Ambient Wash,Drone (Deep Space)');
assert(options.find(o=>o.value==='Guitar (Noise)').label.includes('unavailable'),'unavailable option is marked');
assert(options.find(o=>o.value==='Guitar (Noise)').title.includes('Machine'),'reason travels with the option');
assert.equal(options.find(o=>o.value==='Voice (Lead)').label,'[FULL] Voice (Lead)');
assert.equal(model.begin(0,'Guitar (Noise)',snapshot()).rejected,true,'disabled entry cannot be submitted');

// Admission is not success: before the reply supplies its identity, an early
// snapshot of another pending transaction cannot decide this gesture.
const voice=model.begin(0,'Voice (Lead)',snapshot());
assert.equal(voice.generation,3);assert.equal(voice.epoch,4);assert.equal(voice.requestId,0);
const pendingOther=model.classify(0,snapshot({fullPresetPending:true,fullPresetRequest:2,fullPresetTarget:1,fullPresetGeneration:3,
 fullPresetTerminal:{present:true,request:1,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:8}}));
assert.equal(pendingOther.phase,'submitting','an unacknowledged gesture is not finalized by a foreign pending snapshot');
assert.equal(pendingOther.status,'queued');
assert.equal(model.selectValue(0,snapshot()),'Voice (Lead)','pending selection displays its own requested name');
model.setRequest(voice,2);
const owner=snapshot({fullPresetPending:true,fullPresetRequest:2,fullPresetTarget:0,fullPresetGeneration:3});
assert.equal(model.classify(0,owner).phase,'pending');
assert.equal(model.classify(0,{...owner,fullPresetTarget:1}).phase,'unconfirmed','target identity is exact');
assert.equal(model.classify(0,{...owner,fullPresetRequest:99}).phase,'unconfirmed','an acknowledged request is never confirmed by another pending identity');
assert.equal(model.classify(0,{...owner,fullPresetGeneration:2}).phase,'unconfirmed','generation identity is exact');
assert.equal(model.setRequest({track:1},3),false,'stale intent cannot take a newer request id');

// Exact ready terminal: the request's own evidence is shown and the label is
// derived from the settings audio adopted. Any later settings change clears it.
const ready=snapshot({fullPresetPending:false,fullPresetTerminal:{present:true,request:2,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:16,settingsMatch:true,settings:presetSettings}});
const terminal=model.classify(0,ready);assert.equal(terminal.phase,'terminal');assert.equal(terminal.status,'ready');assert.equal(terminal.accepted,true);
model.finish(voice,terminal,ready);
assert.equal(model.selectValue(0,ready),'Voice (Lead)','ready adopts the factory label');
assert.equal(model.selectValue(0,snapshot({tracks:[{...ready.tracks[0],compressor:{enabled:true,values:[9]}},ready.tracks[1]]})),'','manual/MIDI settings change invalidates the stale factory label');
// A fresh model shows unselected (never a stale factory name after reload).
const reloaded=new Model({now:()=>time});
assert.equal(reloaded.selectValue(0,ready),'','reopened editor does not invent a preset label');

// A retained terminal from an older request cannot confirm a new selection; a
// later exact terminal can. Timeout alone is unconfirmed, never success.
const second=model.begin(1,'Ambient Pad',snapshot());
const retainedOld=snapshot({fullPresetTerminal:{present:true,request:2,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:16,settingsMatch:true,settings:presetSettings}});
assert.equal(model.classify(1,retainedOld).phase,'submitting','an unacknowledged selection is not decided by an old ready terminal');
time+=8001;assert.equal(model.classify(1,retainedOld).phase,'unconfirmed','timeout is unconfirmed');
const late=snapshot({fullPresetTerminal:{present:true,request:3,target:1,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:21,settingsMatch:true,settings:otherSettings}});
model.setRequest(second,3);
assert.equal(model.classify(1,retainedOld).phase,'waiting','an acknowledged request still does not borrow an old terminal');
assert.equal(model.classify(1,late).status,'ready','exact late terminal still confirms its own request');

// Superseded audio still clears the stale factory label; admission rejection
// changes no settings, so the previous coherent label survives.
const superseded=model.begin(0,'Voice (Lead)',snapshot());
model.setRequest(superseded,4);
const supersededTerminal={present:true,request:4,target:0,generation:3,status:'superseded',accepted:false,audioReady:true,callbackSerial:17};
const sup=model.classify(0,snapshot({fullPresetTerminal:supersededTerminal}));
assert.equal(sup.status,'superseded');assert.equal(sup.audioReady,true);assert.equal(sup.accepted,false);
model.finish(superseded,sup,snapshot({fullPresetTerminal:supersededTerminal}));
assert.equal(model.selectValue(0,snapshot({fullPresetTerminal:supersededTerminal})),'','superseded presentation does not keep the factory label');
// Rejected admission (busy) keeps the coherent settings label and never claims
// the request was queued or applied.
const clean=model.begin(0,'Voice (Lead)',snapshot());
model.setRequest(clean,7);
const cleanReady=snapshot({fullPresetTerminal:{present:true,request:7,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:30,settingsMatch:true,settings:presetSettings}});
model.finish(clean,model.classify(0,cleanReady),cleanReady);
assert.equal(model.selectValue(0,cleanReady),'Voice (Lead)');
const busy=model.begin(0,'Ambient Pad',snapshot());
model.fail(busy,'Full preset unavailable or busy');
const rejected=model.classify(0,snapshot({fullPresetTerminal:{present:true,request:7,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:30}}));
assert.equal(rejected.phase,'rejected');assert.equal(rejected.requestId,0);
model.finish(busy,rejected,snapshot());
assert.equal(model.selectValue(0,cleanReady),'Voice (Lead)','a rejected selection preserves the previous label and terminal');
// A timeout is unconfirmed but keeps the last proven label and remains open to
// its own exact late terminal; it never becomes a cached terminal failure.
const timed=model.begin(0,'Ambient Pad',snapshot());model.setRequest(timed,8);time+=9000;
const unconfirmed=model.classify(0,cleanReady);assert.equal(unconfirmed.phase,'unconfirmed');
assert.equal(model.selectValue(0,cleanReady),'Voice (Lead)','timeout keeps the last proven settings label');
const lateReady=snapshot({fullPresetTerminal:{...cleanReady.fullPresetTerminal,request:8,target:0}});
assert.equal(model.classify(0,lateReady).status,'ready','an exact late terminal still confirms after the timeout');
model.finish(timed,model.classify(0,lateReady),lateReady);
assert.equal(model.selectValue(0,lateReady),'Ambient Pad','the confirmed late terminal adopts its label');

// Generation prepare and target clear invalidate a pending request explicitly.
const generation=model.begin(0,'Ambient Pad',snapshot());model.setRequest(generation,9);
assert.equal(model.classify(0,snapshot({generation:4,fullPresetPending:true,fullPresetRequest:9,fullPresetTarget:0,fullPresetGeneration:4})).status,'stale');
const cleared=model.begin(0,'Ambient Pad',snapshot());model.setRequest(cleared,10);
assert.equal(model.classify(0,snapshot({tracks:[{...snapshot().tracks[0],clearEpoch:5},snapshot().tracks[1]],fullPresetPending:true,fullPresetRequest:10,fullPresetTarget:0,fullPresetGeneration:3})).status,'cancelled');
model.clear(0);assert.equal(model.current(0),null);assert.equal(model.selectValue(0,ready),'');

// Diagnostic selectors isolate each counterexample; default CTest runs both.
if(process.argv[2]!=='ack'){
 const delayed=new Model({now:()=>1000});
 const intent=delayed.begin(0,'Voice (Lead)',snapshot());delayed.setRequest(intent,61);
 // Native retains the successful preset terminal after a later manual chain
 // edit. The UI's FIRST observation of that terminal can already contain Q.
 const changedBeforeFirstRender=snapshot({tracks:[{...ready.tracks[0],signalChain:'Q'},ready.tracks[1]],
  fullPresetTerminal:{...ready.fullPresetTerminal,request:61}});
 delayed.finish(intent,delayed.classify(0,changedBeforeFirstRender),changedBeforeFirstRender);
 console.log('AUDIT delayed factory label:',delayed.selectValue(0,changedBeforeFirstRender));
 assert.equal(delayed.selectValue(0,changedBeforeFirstRender),'',
  'AUDIT FAILURE: first-observed ready terminal must not certify newer manual settings as the factory preset');
}
if(process.argv[2]!=='label'){
 const delayedAck=new Model({now:()=>1000});
 const intent=delayedAck.begin(0,'Voice (Lead)',snapshot());
 const early=snapshot({fullPresetPending:true,fullPresetRequest:71,fullPresetTarget:0,fullPresetGeneration:3});
 const beforeReply=delayedAck.classify(0,early);
 // Reproduce AionFullPresetUI.render's completion handling while the admission
 // promise is still in flight; no request ID is guessed from the snapshot.
 if(['terminal','unconfirmed','rejected'].includes(beforeReply.phase))delayedAck.finish(intent,beforeReply,early);
 delayedAck.setRequest(intent,71);
 const afterReply=delayedAck.classify(0,snapshot({fullPresetTerminal:{...ready.fullPresetTerminal,request:71}}));
 console.log('AUDIT delayed admission reply:',JSON.stringify(afterReply));
 assert.equal(afterReply.status,'ready',
  'AUDIT FAILURE: an admission reply arriving after a pending poll must still observe its own exact completion');
}
// Extended coverage: first observation after a member/MIDI edit, newer same/
// different target intent, delayed rejection, historical fact vs current clear,
// local queue abandonment and the ordered page queue's FIFO/barrier behavior.
{
 const midi=new Model({now:()=>2000});
 const intent=midi.begin(0,'Voice (Lead)',snapshot());midi.setRequest(intent,81);
 const midiEdit=snapshot({tracks:[{...ready.tracks[0],compressor:{enabled:true,values:[9]}},ready.tracks[1]],
  fullPresetTerminal:{...ready.fullPresetTerminal,request:81}});
 midi.finish(intent,midi.classify(0,midiEdit),midiEdit);
 assert.equal(midi.selectValue(0,midiEdit),'','a member/MIDI edit before first observation invalidates the factory label');
 assert.equal(midi.classify(0,midiEdit).status,'ready','the historical ready/audio fact remains truthful');
}
{
 const newer=new Model({now:()=>3000});
 const first=newer.begin(0,'Voice (Lead)',snapshot());newer.setRequest(first,91);
 const second=newer.begin(0,'Ambient Pad',snapshot());
 assert.equal(newer.setRequest(first,92),false,'a newer same-target intent owns the id slot');
 assert.equal(newer.setRequest(second,93),true);
 const lateFirst=snapshot({fullPresetTerminal:{...ready.fullPresetTerminal,request:91}});
 assert.equal(newer.selectValue(0,lateFirst),'Ambient Pad','an old reply/terminal cannot label over the newer intent');
 const secondReady=snapshot({fullPresetTerminal:{present:true,request:93,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:42,settingsMatch:true,settings:presetSettings}});
 assert.equal(newer.classify(0,secondReady).status,'ready');
 newer.finish(second,newer.classify(0,secondReady),secondReady);
 assert.equal(newer.selectValue(0,secondReady),'Ambient Pad');
}
{
 const cross=new Model({now:()=>4000});
 const a=cross.begin(0,'Voice (Lead)',snapshot());cross.setRequest(a,101);
 const b=cross.begin(1,'Ambient Pad',snapshot());cross.setRequest(b,102);
 assert.equal(cross.classify(0,snapshot({fullPresetPending:true,fullPresetRequest:102,fullPresetTarget:1,fullPresetGeneration:3})).phase,'unconfirmed','another target pending cannot confirm track 0');
 assert.equal(cross.classify(1,snapshot({fullPresetTerminal:{...ready.fullPresetTerminal,request:101}})).phase,'waiting','track 1 does not borrow track 0 terminal');
 assert.equal(cross.selectValue(1,snapshot()),'Ambient Pad');
}
{
 const rejected=new Model({now:()=>5000});
 const intent=rejected.begin(0,'Voice (Lead)',snapshot());
 assert.equal(rejected.classify(0,snapshot({fullPresetPending:true,fullPresetRequest:1})).phase,'submitting');
 rejected.fail(intent,'Full preset unavailable or busy');
 assert.equal(rejected.classify(0,snapshot()).phase,'rejected');
 assert.equal(rejected.setRequest(intent,111),false,'a delayed success reply cannot revive a rejected admission');
 assert.equal(rejected.classify(0,snapshot()).phase,'rejected');
}
{
 const cleared=new Model({now:()=>6000});
 const intent=cleared.begin(0,'Voice (Lead)',snapshot());cleared.setRequest(intent,121);
 const clearedSnap=snapshot({tracks:[{...ready.tracks[0],clearEpoch:5},ready.tracks[1]],
  fullPresetTerminal:{present:true,request:121,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:51,settingsMatch:false}});
 assert.equal(cleared.classify(0,clearedSnap).status,'cancelled','current clear invalidates the intent');
 cleared.finish(intent,cleared.classify(0,clearedSnap),clearedSnap);
 assert.equal(cleared.selectValue(0,clearedSnap),'','no factory label after a clear');
 assert.equal(clearedSnap.fullPresetTerminal.status,'ready','the historical terminal keeps its ready status');
 assert.equal(clearedSnap.fullPresetTerminal.audioReady,true,'the historical terminal keeps its audio fact');
}
{
 const local=new Model({now:()=>7000});
 const intent=local.begin(0,'Voice (Lead)',snapshot());
 local.abandon(intent,'cleared before dispatch');
 const outcome=local.classify(0,snapshot());
 assert.equal(outcome.status,'cancelled');assert.equal(outcome.audioReady,false);
 assert.equal(local.selectValue(0,snapshot()),'','an abandoned queued gesture has no label');
}
{
 // Ordered page queue: older unsent edits are ahead of the newer preset; a held
 // older command prevents it overtaking; DEL/STOP retire queued work and stay
 // as the barrier. This uses the production AionCommandQueue, not a mock.
 const queueScope={window:{}};vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/controls.js'),'utf8'),queueScope);
 const Queue=queueScope.window.AionCommandQueue;
 const queue=new Queue({ready:()=>false,run:async()=>{},notify:()=>{}});
 queue.enqueue(()=>null,{key:'edit',track:0});
 queue.enqueue(()=>null,{key:'preset',track:0});
 assert.deepEqual([...queue.items].map(i=>i.key),['edit','preset'],'FIFO: an older unsent edit is ahead of the newer preset');
 const held=new Queue({ready:()=>true,run:async()=>{},notify:()=>{}});
 held.enqueue(()=>Queue.wait,{key:'edit',track:0});
 held.enqueue(()=>null,{key:'preset',track:0});
 held.pump();
 assert.deepEqual([...held.items].map(i=>i.key),['edit','preset'],'a held older command prevents the preset overtaking it');
 const clearedQueue=new Queue({ready:()=>false,run:async()=>{},notify:()=>{}});
 const drops=[];clearedQueue.enqueue(()=>null,{key:'edit',track:0,abandon:r=>drops.push('edit:'+r)});
 clearedQueue.enqueue(()=>null,{key:'preset',track:0,abandon:r=>drops.push('preset:'+r)});
 clearedQueue.enqueue(()=>null,{key:'del',track:0,clearTrack:true});
 assert.deepEqual(drops,['edit:cleared','preset:cleared'],'DEL retires every queued item for its track');
 assert.deepEqual([...clearedQueue.items].map(i=>i.key),['del'],'the clear is the only remaining item');
 const stoppedQueue=new Queue({ready:()=>false,run:async()=>{},notify:()=>{}});
 const stopped=[];stoppedQueue.enqueue(()=>null,{key:'edit',track:0,abandon:r=>stopped.push('edit:'+r)});
 stoppedQueue.enqueue(()=>null,{key:'preset',track:0,abandon:r=>stopped.push('preset:'+r)});
 stoppedQueue.enqueue(()=>null,{key:'stop',stop:true});
 assert.deepEqual(stopped,['edit:stopped','preset:stopped'],'STOP retires queued ordinary work');
 assert.deepEqual([...stoppedQueue.items].map(i=>i.key),['stop'],'the stop barrier is first');
 const limited=new Queue({ready:()=>false,run:async()=>{},notify:()=>{},limit:1});
 const full=[];limited.enqueue(()=>null,{key:'one'});limited.enqueue(()=>null,{key:'two',abandon:r=>full.push(r)});
 assert.deepEqual(full,['queue-full'],'a full queue abandons the new gesture instead of leaving it pending');
 let queueReady=false,queueTime=1000;
 const expiry=new Queue({ready:()=>queueReady,run:async()=>{},notify:()=>{},now:()=>queueTime});
 const expired=[];expiry.enqueue(()=>null,{key:'preset',abandon:r=>expired.push(r)});
 queueReady=true;queueTime=5000;expiry.pump();
 assert.deepEqual(expired,['expired'],'a queued preset expires boundedly and is abandoned');
}
console.log('PASS full preset controller: 21/18 catalog, exact request/target/generation evidence, no borrowed terminal, pending/ready/superseded/cancelled/stale/busy, stale-label invalidation and reload unselected');
