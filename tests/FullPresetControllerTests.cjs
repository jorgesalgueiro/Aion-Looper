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
const snapshot=patch=>({generation:3,audioReady:true,sampleRate:48000,
 tracks:[{clearEpoch:4,...settings('preset','CQBATFODVKZG')},{clearEpoch:9,...settings('other')}],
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

// Admission is not success: while request 2 is pending only request 2's own
// identity may claim it. A retained terminal for request 1 is never borrowed.
const voice=model.begin(0,'Voice (Lead)',snapshot());
assert.equal(voice.generation,3);assert.equal(voice.epoch,4);assert.equal(voice.requestId,0);
const pendingOther=model.classify(0,snapshot({fullPresetPending:true,fullPresetRequest:2,fullPresetTarget:1,fullPresetGeneration:3,
 fullPresetTerminal:{present:true,request:1,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:8}}));
assert.equal(pendingOther.phase,'unconfirmed','a different pending request is never this request');
assert.equal(pendingOther.status,'unconfirmed');
assert.equal(model.selectValue(0,snapshot()),'Voice (Lead)','pending selection displays its own requested name');
model.setRequest(voice,2);
const owner=snapshot({fullPresetPending:true,fullPresetRequest:2,fullPresetTarget:0,fullPresetGeneration:3});
assert.equal(model.classify(0,owner).phase,'pending');
assert.equal(model.classify(0,{...owner,fullPresetTarget:1}).phase,'unconfirmed','target identity is exact');
assert.equal(model.classify(0,{...owner,fullPresetGeneration:2}).phase,'unconfirmed','generation identity is exact');
assert.equal(model.setRequest({track:1},3),false,'stale intent cannot take a newer request id');

// Exact ready terminal: the request's own evidence is shown and the label is
// derived from the settings audio adopted. Any later settings change clears it.
const ready=snapshot({fullPresetPending:false,fullPresetTerminal:{present:true,request:2,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:16}});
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
const retainedOld=snapshot({fullPresetTerminal:{present:true,request:2,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:16}});
assert.equal(model.classify(1,retainedOld).phase,'waiting','old ready terminal is not borrowed');
time+=8001;assert.equal(model.classify(1,retainedOld).phase,'unconfirmed','timeout is unconfirmed');
const late=snapshot({fullPresetTerminal:{present:true,request:3,target:1,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:21}});
model.setRequest(second,3);assert.equal(model.classify(1,late).status,'ready','exact late terminal still confirms its own request');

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
const cleanReady=snapshot({fullPresetTerminal:{present:true,request:7,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:30}});
model.finish(clean,model.classify(0,cleanReady),cleanReady);
assert.equal(model.selectValue(0,cleanReady),'Voice (Lead)');
const busy=model.begin(0,'Ambient Pad',snapshot());
model.fail(busy,'Full preset unavailable or busy');
const rejected=model.classify(0,snapshot({fullPresetTerminal:{present:true,request:7,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:30}}));
assert.equal(rejected.phase,'rejected');assert.equal(rejected.requestId,0);
model.finish(busy,rejected,snapshot());
assert.equal(model.selectValue(0,cleanReady),'Voice (Lead)','a rejected selection preserves the previous label and terminal');
// An unconfirmed timeout also changed no settings; it must not erase the last
// proven coherent label, and it never claims success.
const timed=model.begin(0,'Ambient Pad',snapshot());model.setRequest(timed,8);time+=9000;
const unconfirmed=model.classify(0,cleanReady);assert.equal(unconfirmed.phase,'unconfirmed');
model.finish(timed,unconfirmed,cleanReady);assert.equal(model.selectValue(0,cleanReady),'Voice (Lead)','timeout keeps the last proven settings label');

// Generation prepare and target clear invalidate a pending request explicitly.
const generation=model.begin(0,'Ambient Pad',snapshot());model.setRequest(generation,9);
assert.equal(model.classify(0,snapshot({generation:4,fullPresetPending:true,fullPresetRequest:9,fullPresetTarget:0,fullPresetGeneration:4})).status,'stale');
const cleared=model.begin(0,'Ambient Pad',snapshot());model.setRequest(cleared,10);
assert.equal(model.classify(0,snapshot({tracks:[{...snapshot().tracks[0],clearEpoch:5},snapshot().tracks[1]],fullPresetPending:true,fullPresetRequest:10,fullPresetTarget:0,fullPresetGeneration:3})).status,'cancelled');
model.clear(0);assert.equal(model.current(0),null);assert.equal(model.selectValue(0,ready),'');
console.log('PASS full preset controller: 21/18 catalog, exact request/target/generation evidence, no borrowed terminal, pending/ready/superseded/cancelled/stale/busy, stale-label invalidation and reload unselected');
