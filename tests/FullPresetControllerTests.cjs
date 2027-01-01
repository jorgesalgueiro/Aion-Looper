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
const names=['Init / Clean','Voice (Lead)','Drums (Punch)','Bass (Solid)','Guitar (Acoustic)','Guitar (Rock)','Guitar (Psychedelic)','Guitar (Noise)','Style: Dub','Style: Noise Rock','Lo-Fi Tape','Ambient Wash','Ambient Pad','Electronic Pulse','Cinematic Score','Drone (Deep Space)','Exp Glitch Texture','Style: Experimental','Style: Rock','Master (Glue)','Voice (Radio)','Vocal Air','Guitar Crunch','Bass Heavy','Dub Echo','Arp Cascade','Ethereal','Drone Void','Drone Grit','Industrial Drums','Master Glue'];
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
assert.equal(options.length,31,'native 31-entry order (21 legacy + 10 curated)');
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
 // Replaced expectation (the previous version asserted `cancelled` for a request
 // whose exact ready terminal was first observed AFTER a clear, which is
 // implementation-coupled to the repaired defect: the model fabricated a
 // no-audio cancellation although native proof says the preset reached audio).
 // Truthful model outcome: the historical ready/audio commit is preserved while
 // the cleared target no longer owns a current label/status. The separate
 // pending-clear/no-commit cancellation case at line 114 above is retained.
 const cleared=new Model({now:()=>6000});
 const intent=cleared.begin(0,'Voice (Lead)',snapshot());cleared.setRequest(intent,121);
 const clearedSnap=snapshot({tracks:[{...ready.tracks[0],clearEpoch:5},ready.tracks[1]],
  fullPresetTerminal:{present:true,request:121,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:51,settingsMatch:false}});
 const outcome=cleared.classify(0,clearedSnap);
 assert.equal(outcome.status,'ready','a clear after the proven commit cannot become a no-audio cancellation');
 assert.equal(outcome.accepted,true,'the historical presentation acceptance is retained');
 assert.equal(outcome.audioReady,true,'the historical audio completion is retained');
 assert.equal(outcome.requestId,121,'the historical request identity is retained');
 assert.equal(outcome.currentValid,false,'the cleared target no longer owns the completion');
 assert.equal(outcome.lifecycle,'cleared','the current lifecycle is reported separately');
 cleared.finish(intent,outcome,clearedSnap);
 assert.equal(cleared.selectValue(0,clearedSnap),'','no factory label after a clear');
 assert.equal(cleared.classify(0,clearedSnap).status,'ready','the retained outcome keeps the exact commit');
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
// Owner audit: historical audio evidence and current presentation lifetime are
// independent, including when a lifecycle change precedes the first render.
if(process.argv[2]!=='audit-generation'){
 const history=new Model({now:()=>8000});
 const intent=history.begin(0,'Voice (Lead)',snapshot());history.setRequest(intent,131);
 const afterClear=snapshot({tracks:[{...ready.tracks[0],clearEpoch:5},ready.tracks[1]],
  fullPresetTerminal:{...ready.fullPresetTerminal,request:131,settingsMatch:false}});
 const outcome=history.classify(0,afterClear);
 console.log('AUDIT first ready observed after clear:',JSON.stringify(outcome));
 assert.equal(outcome.audioReady,true,
  'AUDIT FAILURE: a current clear must not erase the exact historical audio commit');
 assert.equal(outcome.requestId,131);
}
if(process.argv[2]!=='audit-history'){
 const lifecycle=new Model({now:()=>9000});
 const intent=lifecycle.begin(0,'Voice (Lead)',snapshot());lifecycle.setRequest(intent,141);
 const completed=snapshot({fullPresetTerminal:{...ready.fullPresetTerminal,request:141}});
 lifecycle.finish(intent,lifecycle.classify(0,completed),completed);
 assert.equal(lifecycle.selectValue(0,completed),'Voice (Lead)');
 // Prepare retains confirmed FX settings and the historical terminal, but the
 // current generation no longer owns that label. No new preset is applied.
 const prepared={...completed,generation:4};
 console.log('AUDIT completed label after prepare:',lifecycle.selectValue(0,prepared));
 assert.equal(lifecycle.selectValue(0,prepared),'',
  'AUDIT FAILURE: a completed intent must not retain its factory label across generation change');
}
// Ordering matrix: the exact historical audio completion and the CURRENT
// generation/clear ownership are separate facts. The native Processor regression
// (AUDIT preset historical fact, tests/FullPresetProcessorTests.cpp) publishes
// exactly these snapshot shapes: after a reprepare the current generation moved
// while the retained terminal keeps its admitted generation and a valid settings
// match; after a target DEL and after a clear-all the clear epoch moved and
// settingsMatch is false while the terminal keeps its ready/audio evidence.
{
 // 1) Ready adopted BEFORE the lifecycle change: a finished intent keeps its
 // historical ready/audio fact and loses only the current label/status.
 const before=new Model({now:()=>10000});
 const intent=before.begin(0,'Voice (Lead)',snapshot());before.setRequest(intent,151);
 const readySnap=snapshot({fullPresetTerminal:{present:true,request:151,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:61,settingsMatch:true,settings:presetSettings}});
 const adopted=before.classify(0,readySnap);
 assert.equal(adopted.status,'ready');
 before.finish(intent,adopted,readySnap);
 assert.equal(before.selectValue(0,readySnap),'Voice (Lead)');
 const clearAfter=snapshot({tracks:[{...readySnap.tracks[0],clearEpoch:5},readySnap.tracks[1]],
  fullPresetTerminal:{...readySnap.fullPresetTerminal,settingsMatch:false}});
 const kept=before.classify(0,clearAfter);
 assert.equal(kept.status,'ready','a later clear never rewrites the finished request');
 assert.equal(kept.audioReady,true);assert.equal(kept.accepted,true);assert.equal(kept.requestId,151);
 assert.equal(kept.currentValid,false);assert.equal(kept.lifecycle,'cleared');
 assert.equal(before.selectValue(0,clearAfter),'','a later clear drops the current label');
 assert.equal(clearAfter.fullPresetTerminal.audioReady,true,'the raw terminal keeps the audio fact');
}
{
 // 2) Ready adopted BEFORE a reprepare: the retained terminal/settings still
 // match, but the label's own generation identity no longer owns the target.
 const prepared=new Model({now:()=>10500});
 const intent=prepared.begin(0,'Voice (Lead)',snapshot());prepared.setRequest(intent,152);
 const readySnap=snapshot({fullPresetTerminal:{present:true,request:152,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:62,settingsMatch:true,settings:presetSettings}});
 prepared.finish(intent,prepared.classify(0,readySnap),readySnap);
 assert.equal(prepared.selectValue(0,readySnap),'Voice (Lead)');
 const reconfigured={...readySnap,generation:4};
 const after=prepared.classify(0,reconfigured);
 assert.equal(after.status,'ready');assert.equal(after.audioReady,true);
 assert.equal(after.currentValid,false);assert.equal(after.lifecycle,'reconfigured');
 assert.equal(prepared.selectValue(0,reconfigured),'','a completed label does not cross an audio generation');
}
{
 // 3) Clear BEFORE the admission reply: the live promise is not finalized as a
 // local cancellation, and the acknowledged request with no completion of its
 // own still reports an honest no-audio terminal.
 const pendingClear=new Model({now:()=>11000});
 const intent=pendingClear.begin(0,'Voice (Lead)',snapshot());
 const clearedBeforeAck=snapshot({tracks:[{...snapshot().tracks[0],clearEpoch:5},snapshot().tracks[1]]});
 const unconfirmed=pendingClear.classify(0,clearedBeforeAck);
 assert.equal(unconfirmed.phase,'unconfirmed','an unacknowledged request is not finalized by a clear');
 assert.equal(unconfirmed.requestId,0);
 assert.equal(pendingClear.setRequest(intent,161),true,'the late admission reply still installs its own identity');
 const noEvidence=pendingClear.classify(0,clearedBeforeAck);
 assert.equal(noEvidence.status,'cancelled','no matching completion: cancellation stays honest');
 assert.equal(noEvidence.audioReady,false);
}
{
 // 4) Prepare BEFORE the admission reply: same lifetime rule, then the
 // acknowledged request gets its own honest stale terminal.
 const pendingPrepare=new Model({now:()=>11500});
 const intent=pendingPrepare.begin(0,'Voice (Lead)',snapshot());
 const movedGeneration=snapshot({generation:4});
 assert.equal(pendingPrepare.classify(0,movedGeneration).phase,'unconfirmed');
 assert.equal(pendingPrepare.setRequest(intent,171),true);
 const after=pendingPrepare.classify(0,movedGeneration);
 assert.equal(after.status,'stale');assert.equal(after.audioReady,false);
 pendingPrepare.finish(intent,after,movedGeneration);
 assert.equal(pendingPrepare.selectValue(0,movedGeneration),'');
}
{
 // 5) A foreign request/target/generation is never borrowed, and an acknowledged
 // request with no completion of its own follows the current lifecycle.
 const foreign=new Model({now:()=>12000});
 const intent=foreign.begin(0,'Voice (Lead)',snapshot());foreign.setRequest(intent,181);
 const otherTerminal=snapshot({fullPresetTerminal:{present:true,request:999,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:70,settingsMatch:true,settings:presetSettings}});
 assert.equal(foreign.classify(0,otherTerminal).phase,'waiting','an unrelated terminal is not this request\'s evidence');
 const wrongGeneration=snapshot({fullPresetTerminal:{present:true,request:181,target:0,generation:4,status:'ready',accepted:true,audioReady:true,callbackSerial:70,settingsMatch:true,settings:presetSettings}});
 assert.equal(foreign.classify(0,wrongGeneration).phase,'unconfirmed','a terminal generation must match the admitted generation');
 assert.equal(foreign.classify(0,snapshot({generation:4,fullPresetTerminal:{present:false}})).status,'stale');
 assert.equal(foreign.classify(0,snapshot({tracks:[{...snapshot().tracks[0],clearEpoch:5},snapshot().tracks[1]],fullPresetTerminal:{present:false}})).status,'cancelled');
}
{
 // 6) Finished ready, then a local reset: the historical outcome is not replayed
 // and a later selection starts from its own identity.
 const reset=new Model({now:()=>12500});
 const intent=reset.begin(0,'Voice (Lead)',snapshot());reset.setRequest(intent,191);
 const readySnap=snapshot({fullPresetTerminal:{present:true,request:191,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:80,settingsMatch:true,settings:presetSettings}});
 reset.finish(intent,reset.classify(0,readySnap),readySnap);
 assert.equal(reset.selectValue(0,readySnap),'Voice (Lead)');
 reset.clear(0);
 assert.equal(reset.current(0),null);
 assert.equal(reset.selectValue(0,readySnap),'','a reset does not resurrect the previous label');
 const next=reset.begin(0,'Ambient Pad',snapshot());
 assert.equal(next.requestId,0);
 assert.equal(reset.selectValue(0,readySnap),'Ambient Pad','a new selection owns the selector again');
 assert.equal(reset.classify(0,readySnap).phase,'submitting','the old ready terminal does not confirm the new gesture');
}
{
 // 7) A proven label survives only while its own lifecycle identity is current: a
 // rejected later selection changes nothing, but a clear invalidates the older
 // label and it never reappears even when the old snapshot returns.
 const labels=new Model({now:()=>13000});
 const intent=labels.begin(0,'Voice (Lead)',snapshot());labels.setRequest(intent,201);
 const readySnap=snapshot({fullPresetTerminal:{present:true,request:201,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:81,settingsMatch:true,settings:presetSettings}});
 labels.finish(intent,labels.classify(0,readySnap),readySnap);
 assert.equal(labels.selectValue(0,readySnap),'Voice (Lead)');
 const rejected=labels.begin(0,'Ambient Pad',snapshot());
 labels.fail(rejected,'Full preset unavailable or busy');
 assert.equal(labels.selectValue(0,readySnap),'Voice (Lead)','a rejected selection preserves the older label');
 const clearedSnap=snapshot({tracks:[{...readySnap.tracks[0],clearEpoch:5},readySnap.tracks[1]],
  fullPresetTerminal:{...readySnap.fullPresetTerminal,settingsMatch:false}});
 assert.equal(labels.selectValue(0,clearedSnap),'','the older label validates its own clear epoch');
 assert.equal(labels.selectValue(0,readySnap),'','a cleared label does not reappear when the old snapshot returns');
}
{
 // 8) A dispatched request whose bridge completion was lost is UNKNOWN delivery,
 // not a native refusal. The bridge id is transport correlation, not the native
 // admission id, so no snapshot terminal may be borrowed to confirm it. A clear
 // or reprepare cannot fabricate a no-audio cancellation, and a newer explicit
 // gesture replaces the unconfirmed intent without resubmitting it.
 const lost=new Model({now:()=>14000});
 const intent=lost.begin(0,'Voice (Lead)',snapshot());
 assert.equal(lost.classify(0,snapshot()).phase,'submitting');
 assert.equal(lost.lostDelivery(intent,211),true);
 assert.equal(intent.transportId,211);
 assert.equal(intent.requestId,0,'the bridge correlation id is never installed as the native admission id');
 const unknown=lost.classify(0,snapshot());
 assert.equal(unknown.phase,'unconfirmed');
 assert.equal(unknown.status,'unconfirmed');
 assert.equal(unknown.requestId,0);
 assert.equal(unknown.accepted,undefined,'unknown delivery cannot claim admission was rejected');
 assert.equal(unknown.audioReady,undefined,'unknown delivery cannot claim audio never happened');
 assert.equal(scope.window.AionFullPresetStatusText(unknown),'unconfirmed — check state');
 const clearedSnap=snapshot({tracks:[{...snapshot().tracks[0],clearEpoch:5},snapshot().tracks[1]]});
 assert.equal(lost.classify(0,clearedSnap).phase,'unconfirmed','a clear after dispatched delivery stays unknown');
 assert.equal(lost.classify(0,{...snapshot(),generation:4}).phase,'unconfirmed','a reprepare after dispatched delivery stays unknown');
 // A terminal or pending snapshot whose native request happens to equal the
 // bridge's transport id is still not this request's identity.
 const borrowed=snapshot({fullPresetTerminal:{present:true,request:211,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:91,settingsMatch:true,settings:presetSettings}});
 assert.equal(lost.classify(0,borrowed).phase,'unconfirmed','a bridge id never confirms a native terminal');
 assert.equal(lost.selectValue(0,borrowed),'','unknown delivery borrows no factory label');
 const pending=snapshot({fullPresetPending:true,fullPresetRequest:211,fullPresetTarget:0,fullPresetGeneration:3});
 assert.equal(lost.classify(0,pending).phase,'unconfirmed','a bridge id never matches a native pending identity');
 const newer=new Model({now:()=>15500});
 const stale=newer.begin(0,'Voice (Lead)',snapshot());newer.lostDelivery(stale,213);
 const next=newer.begin(0,'Ambient Pad',snapshot());
 assert.equal(newer.current(0),next);
 assert.equal(newer.lostDelivery(stale,214),false,'a superseded intent cannot take a newer identity');
 assert.equal(newer.classify(0,snapshot()).phase,'submitting','the new explicit gesture starts from its own admission');
 assert.equal(newer.selectValue(0,snapshot()),'Ambient Pad');
}
{
 // 9) The bridge contract maps onto presentation without English-message
 // matching: a never-dispatched local failure keeps the exact error text, while
 // a dispatched/no-reply timeout is unconfirmed even though both reject the
 // promise. Definitive native refusals keep their exact reason.
 const notices=[];
 const ui=scope.window.AionFullPresetUI({rpc:async()=>({ok:true}),current:()=>snapshot(),select:()=>{},notify:message=>notices.push(message)});
 const local=ui.model.begin(0,'Voice (Lead)',snapshot());
 assert.equal(ui.handleTransportError(local,Object.assign(new Error('transport unavailable'),{aionTransport:{code:'send',dispatched:false,requestId:1}})),'rejected');
 const localState=ui.model.classify(0,snapshot());
 assert.equal(localState.phase,'rejected');
 assert.equal(localState.reason,'transport unavailable');
 assert.equal(scope.window.AionFullPresetStatusText(localState),'not applied — transport unavailable');
 const lost=ui.model.begin(0,'Voice (Lead)',snapshot());
 assert.equal(ui.handleTransportError(lost,Object.assign(new Error('Native request timed out'),{aionTransport:{code:'timeout',dispatched:true,requestId:221}})),'unconfirmed');
 const lostState=ui.model.classify(0,snapshot());
 assert.equal(lostState.phase,'unconfirmed','a bridge timeout after dispatch is not a refusal');
 assert.equal(lostState.requestId,0);
 assert.equal(ui.model.current(0).transportId,221);
 assert.equal(scope.window.AionFullPresetStatusText(lostState),'unconfirmed — check state');
 assert(!scope.window.AionFullPresetStatusText(lostState).includes('not submitted'));
 const refused=ui.model.begin(0,'Voice (Lead)',snapshot());
 ui.model.fail(refused,'Audio generation changed');
 const refusedText=scope.window.AionFullPresetStatusText(ui.model.classify(0,snapshot()));
 assert(refusedText.includes('Audio generation changed'),'the exact native rejection reason is preserved');
 assert(!refusedText.includes('busy — not submitted'),'a refusal is not reported as generic busy');
 assert(notices.length>=2);
}
// 10) Shared catalog projection: the production UI maps the native catalog and
// serializes its option key ONCE for a whole multi-row update, while each row
// keeps its own selection/status and a newly bound row renders immediately.
{
 const fakeDocument={createElement(tag){
  assert(tag==='option'||tag==='span','unexpected createElement '+tag);
  return tag==='option'
   ?{tag,value:'',textContent:'',disabled:false,title:''}
   :{tag,className:'',dataset:{},style:{cssText:'',color:''},setAttribute(){},textContent:'',title:''};
 }};
 const makeSelect=()=>({
  dataset:{},disabled:false,title:'',value:'',isConnected:true,adjacent:null,listeners:{},
  options:[{value:'',textContent:'FULL PRESET',disabled:false,title:''}],
  addEventListener(type,fn){this.listeners[type]=fn;},
  insertAdjacentElement(_where,element){this.adjacent=element;return element;},
  remove(index){this.options.splice(index,1);},
  append(option){this.options.push(option);}
 });
 const makeRow=track=>{const control=makeSelect();
  return {track,control,querySelector:selector=>selector==='select[aria-label="Load Complete Loop FX Preset"]'?control:null};};
 const uiScope={window:{},document:fakeDocument};
 vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/signal-chain.js'),'utf8'),uiScope);
 let state=snapshot({tracks:Array.from({length:5},(_,index)=>({clearEpoch:4+index,...presetSettings}))});
 const ui=uiScope.window.AionFullPresetUI({rpc:async()=>({ok:true}),current:()=>state,select:()=>{},notify:()=>{}});
 const model=ui.model;
 let catalogs=0,keys=0;
 const baseCatalog=model.catalog.bind(model),baseKey=model.catalogKey.bind(model);
 model.catalog=snapshotValue=>{catalogs++;return baseCatalog(snapshotValue);};
 model.catalogKey=entries=>{keys++;return baseKey(entries);};
 const rows=[0,1,2,3].map(track=>makeRow(track));
 for(const row of rows)ui.bindRow(row,row.track);
 assert.equal(catalogs,rows.length,'each immediate bind maps its catalog once');
 assert.equal(keys,rows.length,'each immediate bind prepares its key once');
 for(const row of rows){
  assert.equal(row.control.options.length,32,'immediate bind populated the full catalog');
  assert.equal(row.control.options[1].textContent,'[FULL] Init / Clean');
  assert.equal(row.control.adjacent.className,'native-full-preset-status');
 }
 catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1,'four connected rows share one catalog map per update');
 assert.equal(keys,1,'four connected rows share one catalog key per update');
 // Per-row presentation intent stays independent inside that shared projection.
 model.begin(0,'Ambient Pad',state);
 const rejected=model.begin(1,'Voice (Lead)',state);model.fail(rejected,'busy in this fixture');
 catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1);
 assert.equal(rows[0].control.value,'Ambient Pad');
 assert.equal(rows[1].control.value,'');
 assert.equal(rows[2].control.value,'');
 assert.equal(rows[0].control.adjacent.textContent,'queued');
 assert.equal(rows[1].control.adjacent.textContent,'not applied — busy in this fixture');
 assert.equal(rows[2].control.adjacent.textContent,'');
 // A changed visible field refreshes the options without disturbing row state.
 state=snapshot({tracks:state.tracks,fullPresets:catalog.map((entry,index)=>index===0
  ?{name:'Init / Clean',available:false,status:'needsDecision',reason:'refreshed fixture reason'}
  :entry)});
 catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1);
 const refreshed=rows[0].control.options[1];
 assert.equal(refreshed.disabled,true);
 assert.equal(refreshed.textContent,'[FULL] Init / Clean — unavailable');
 assert.equal(refreshed.title,'refreshed fixture reason');
 assert.equal(rows[0].control.adjacent.textContent,'queued','status is independent of catalog refresh');
 assert.equal(rows[1].control.adjacent.textContent,'not applied — busy in this fixture');
 assert.equal(model.begin(0,'Init / Clean',state).rejected,true,'begin still validates the current availability');
 // Empty and late catalogs clear/repopulate options on the same single projection.
 state=snapshot({tracks:state.tracks,fullPresets:[]});catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1);
 for(const row of rows)assert.equal(row.control.options.length,1,'empty catalog leaves only the placeholder');
 state=snapshot({tracks:state.tracks,fullPresets:catalog});catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1);
 for(const row of rows)assert.equal(row.control.options.length,32,'late catalog repopulates every row');
 // Changed names/order refresh the same option list; option/begin validate the
 // current catalog rather than any previously prepared one.
 const renamed=[...catalog];renamed[1]={...renamed[1],name:'Voice (Lead) renamed'};
 state=snapshot({tracks:state.tracks,fullPresets:[renamed[1],renamed[0],...renamed.slice(2)]});
 catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1);
 assert.equal(rows[0].control.options[1].textContent,'[FULL] Voice (Lead) renamed');
 assert.equal(rows[0].control.options[2].textContent,'[FULL] Init / Clean');
 assert.equal(model.option(state,'Voice (Lead) renamed').value,'Voice (Lead) renamed');
 assert.equal(model.option(state,'Voice (Lead)'),null,'the replaced name is no longer offered');
 state=snapshot({tracks:state.tracks,fullPresets:catalog});
 // A newly attached row renders immediately without touching existing rows.
 const late=makeRow(4);catalogs=0;keys=0;ui.bindRow(late,4);
 assert.equal(catalogs,1);assert.equal(keys,1);
 assert.equal(late.control.options.length,32);
 // Disconnected rows stop consuming the projection; rebinding still renders once.
 rows[3].control.isConnected=false;
 const frozen=rows[3].control.options.length;
 catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1,'the remaining connected rows still share one projection');
 assert.equal(rows[3].control.options.length,frozen,'a disconnected row is not rerendered');
 state=snapshot({tracks:state.tracks,fullPresets:[]});catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,1);assert.equal(keys,1);
 assert.equal(rows[3].control.options.length,frozen,'a removed row keeps its last rendered options');
 for(const row of [rows[0],rows[1],rows[2],late])row.control.isConnected=false;
 catalogs=0;keys=0;ui.update();
 assert.equal(catalogs,0,'an update with no connected rows prepares no catalog');
 assert.equal(keys,0,'an update with no connected rows prepares no key');
 const rebound=makeRow(0);catalogs=0;keys=0;state=snapshot({tracks:state.tracks,fullPresets:catalog});ui.bindRow(rebound,0);
 assert.equal(catalogs,1);assert.equal(keys,1,'a rebound row renders immediately');
 assert.equal(rebound.control.options.length,32);
 console.log('PASS full preset UI catalog projection: immediate bind, one map/key per multi-row update, changed name/order/availability/reason and empty/late refresh, independent row selection/status and disconnected/rebind handling');
}
// 11) Focused selection interaction: a snapshot poll must not rewrite the
// select while the user is navigating an open native popup before change
// commits, yet a refused committed change restores the model value immediately.
{
 const fakeDocument={activeElement:null,createElement(tag){
  assert(tag==='option'||tag==='span','unexpected createElement '+tag);
  return tag==='option'
   ?{tag,value:'',textContent:'',disabled:false,title:''}
   :{tag,className:'',dataset:{},style:{cssText:'',color:''},setAttribute(){},textContent:'',title:''};
 }};
 const control={
  dataset:{},disabled:false,title:'',value:'',isConnected:true,adjacent:null,listeners:{},
  options:[{value:'',textContent:'FULL PRESET',disabled:false,title:''}],
  addEventListener(type,fn){this.listeners[type]=fn;},
  insertAdjacentElement(_where,element){this.adjacent=element;return element;},
  remove(index){this.options.splice(index,1);},
  append(option){this.options.push(option);}
 };
 const emit=(type,event={stopPropagation(){}})=>{
  if(type==='focus')fakeDocument.activeElement=control;
  if(type==='blur'&&fakeDocument.activeElement===control)fakeDocument.activeElement=null;
  control.listeners[type]?.(event);
 };
 const row={track:0,control,querySelector:selector=>selector==='select[aria-label="Load Complete Loop FX Preset"]'?control:null};
 const uiScope={window:{},document:fakeDocument};
 vm.runInNewContext(fs.readFileSync(path.join(root,'resources/native/signal-chain.js'),'utf8'),uiScope);
 const notices=[];let queued=0;
 let state=snapshot({tracks:[{clearEpoch:4,...presetSettings}],audioReady:false});
 const ui=uiScope.window.AionFullPresetUI({rpc:async()=>({ok:true}),current:()=>state,select:()=>{},notify:msg=>notices.push(msg),enqueue:()=>{queued++;}});
 ui.bindRow(row,0);
 assert.equal(control.options.length,32,'catalog ready for focused navigation');
 // The native popup highlights Ambient Pad without committing; a snapshot poll
 // must leave the focused in-progress selection untouched.
 emit('focus');control.value='Ambient Pad';ui.update();
 assert.equal(control.value,'Ambient Pad','focused popup navigation survives a snapshot poll');
 // Committing while audio is unavailable is refused and restores the model
 // value immediately even though the select still owns focus.
 emit('change');
 assert.equal(queued,0,'refused gesture queued no request');
 assert.equal(control.value,'','refused committed change restores the model value while focused');
 assert.equal(ui.model.current(0),null,'refused gesture created no intent');
 assert(notices.length===1&&notices[0].includes('not running'),'refusal reason is reported');
 // A live focused selection is preserved across polls, and its commit records
 // the exact requested preset once.
 state=snapshot({tracks:[{clearEpoch:4,...presetSettings}],audioReady:true});
 emit('focus');control.value='Ambient Pad';ui.update();
 assert.equal(control.value,'Ambient Pad','live focused navigation survives polling');
 emit('change');
 assert.equal(ui.model.current(0).name,'Ambient Pad','commit records the highlighted preset');
 assert.equal(control.value,'Ambient Pad','committed requested label stays displayed');
 // After the gesture settles or blurs, polling owns the displayed value again.
 ui.model.fail(ui.model.current(0),'busy in this fixture');
 control.value='stale';emit('blur');ui.update();
 assert.equal(control.value,'','blurred selector follows the model again');
 // A changed catalog is deferred while the focused popup is open and applied
 // after the user leaves the control, so option indices cannot move mid-gesture.
 state=snapshot({tracks:[{clearEpoch:4,...presetSettings}],fullPresets:catalog.map((entry,index)=>index===0
  ?{...entry,available:false,status:'needsDecision',reason:'changed while focused'}
  :entry)});
 emit('focus');ui.update();
 assert.equal(control.options[1].disabled,false,'focused catalog refresh is deferred during navigation');
 emit('blur');ui.update();
 assert.equal(control.options[1].disabled,true,'deferred catalog refresh applies after blur');
 console.log('PASS full preset focused selection: poll does not clobber open-popup navigation, refused committed change restores immediately, catalog refresh defers while focused and blur returns control to model sync');
}
console.log('PASS full preset controller: 31/28 catalog, exact request/target/generation evidence, no borrowed terminal, pending/ready/superseded/cancelled/stale/busy, stale-label invalidation, unknown delivery without a borrowed identity and reload unselected');
