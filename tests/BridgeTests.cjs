const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict');
const source=fs.readFileSync(path.join(__dirname,'../resources/native/bridge.js'),'utf8');
const signalSource=fs.readFileSync(path.join(__dirname,'../resources/native/signal-chain.js'),'utf8');
const watchdog=setTimeout(()=>{console.error('Bridge lifecycle test did not finish');process.exitCode=1;},10000);
const document=(session,crypto={randomUUID:()=>session})=>{
 const outgoing=[],events=new Map(),timers=new Map(),page=new Map();let serial=0;
 const backend={addEventListener:(type,fn)=>events.set(type,fn),emitEvent:(type,value)=>outgoing.push(value)};
 const context={atob,TextDecoder,Uint8Array,window:{__JUCE__:{backend},crypto,addEventListener:(type,fn)=>page.set(type,fn)},document:{addEventListener(){},querySelectorAll:()=>[]},setTimeout:(fn,ms)=>{assert.equal(ms,5000);const id=++serial;timers.set(id,()=>{timers.delete(id);fn();});return id;},clearTimeout:id=>timers.delete(id)};
 vm.runInNewContext(source,context);
 return {api:context.window.AionNative,backend,outgoing,timers,close:()=>page.get('pagehide')(),complete:message=>events.get('__juce__complete')(message)};
};
(async()=>{
 await require('./AfxFrontendTests.cjs')();
 const packed=document('packed-session');
 const pendingPacked=packed.api.request({operation:'snapshot'});
 const packedId=packed.outgoing[0].resultId;
 const encode=value=>'aion-json-v1:'+Buffer.from(JSON.stringify(value),'utf8').toString('base64');
 for(const result of ['aion-json-v1:not base64','aion-json-v1:'+Buffer.from([0xff]).toString('base64'),encode(null),encode({_aionSession:'obsolete-document',ok:true})])
  packed.complete({promiseId:packedId,result});
 assert.equal(packed.timers.size,1,'malformed/foreign packed replies cannot consume a live document request');
 const packedNumber=0.12345678901234567;
 const packedEvent={promiseId:packedId,result:encode({_aionSession:'packed-session',ok:true,name:'Á 😀 " \\ <tag>',tracks:[{arp:{position:packedNumber},afx:[{label:'色'}]}]})};
 packed.complete(packedEvent);
 const decoded=await pendingPacked;
 assert.equal(decoded.name,'Á 😀 " \\ <tag>');
 assert.equal(decoded.tracks[0].arp.position,packedNumber,'packed replies preserve round-trip precision');
 assert.equal(decoded.tracks[0].afx[0].label,'色','packed metadata decodes UTF-8 without byte corruption');
 assert.equal(packedEvent.result._aionSession,'packed-session','downstream completion observers retain the object envelope');
 assert.equal(packed.timers.size,0);
 const failed=document('transport-failure'),send=failed.backend.emitEvent;
 failed.backend.emitEvent=()=>{throw Error('transport unavailable');};
 const noDispatch=await failed.api.request({operation:'snapshot'}).catch(error=>error);
 assert.equal(noDispatch.message,'transport unavailable');
 assert.equal(noDispatch.aionTransport.code,'send','a synchronous send failure is explicitly never dispatched');
 assert.equal(noDispatch.aionTransport.dispatched,false);
 assert.equal(noDispatch.aionTransport.requestId,1);
 assert.equal(failed.timers.size,0,'Failed native send must immediately release its timeout and pending slot');
 // More failures than the entire queue must not block a later valid request.
 for(let n=0;n<256;++n)await assert.rejects(failed.api.request({operation:'snapshot'}),/transport unavailable/);
 assert.equal(failed.timers.size,0);
 failed.backend.emitEvent=(type,value)=>{JSON.stringify(value);send(type,value);};
 const circular={operation:'snapshot'};circular.self=circular;await assert.rejects(failed.api.request(circular),/circular/i);assert.equal(failed.timers.size,0,'Serialization failure releases its slot');
 const getter={operation:'hello',get bad(){throw Error('payload getter failed');}};await assert.rejects(failed.api.request(getter),/payload getter failed/);assert.equal(failed.timers.size,0);
 failed.backend.emitEvent=send;
 const recovered=[];for(let n=0;n<128;++n)recovered.push(failed.api.request({operation:'hello'}));assert.equal(failed.timers.size,128,'All 128 slots remain available after failed sends');
 for(const request of failed.outgoing)failed.complete({promiseId:request.resultId,result:{ok:true,_aionSession:request.params[0]._aionSession}});
 assert((await Promise.all(recovered)).every(reply=>reply.ok));assert.equal(failed.timers.size,0);
 console.log('PASS: failed transport/serialization/getter cleanup and full pending-capacity recovery without waiting for timeout');
 const old=document('old-document'),current=document('current-document');
 const before=old.api.request({operation:'snapshot'}).catch(error=>error.message),stale=old.outgoing[0];old.close();assert.equal(await before,'Editor closed');assert.equal(old.timers.size,0);
 let value;const after=current.api.request({operation:'snapshot'}).then(reply=>value=reply),active=current.outgoing[0];assert.equal(stale.resultId,active.resultId,'Exercise actual ID reuse after reload');
 current.complete({promiseId:active.resultId,result:{ok:true,value:'old',_aionSession:stale.params[0]._aionSession}});await Promise.resolve();assert.equal(value,undefined,'Old document completion must never resolve a new document request');assert.equal(current.timers.size,1,'Stale reply cannot remove the new timeout');
 current.complete({promiseId:active.resultId,result:{ok:true}});current.complete({promiseId:active.resultId,result:null});await Promise.resolve();assert.equal(value,undefined,'Missing/malformed envelope cannot resolve current request');
 current.complete({promiseId:active.resultId,result:{ok:true,value:'current',_aionSession:active.params[0]._aionSession}});await after;assert.equal(value.value,'current');assert.equal(current.timers.size,0);assert(!('_aionSession' in value),'Correlation envelope is not exposed to UI callers');
 // Same-document responses can arrive out of order; unknown/duplicate IDs do nothing.
 const a=current.api.request(Object.freeze({operation:'hello',_aionSession:'caller-cannot-override'})),b=current.api.request({operation:'not-supported'}),first=current.outgoing.at(-2),second=current.outgoing.at(-1);
 assert.equal(first.params[0]._aionSession,'current-document');
 current.complete({promiseId:99999,result:{_aionSession:'current-document'}});current.complete({promiseId:second.resultId,result:{ok:false,error:'Unknown operation',_aionSession:'current-document'}});current.complete({promiseId:first.resultId,result:{ok:true,_aionSession:'current-document'}});assert.equal((await a).ok,true);assert.equal((await b).error,'Unknown operation');assert.equal(current.timers.size,0);
 current.complete({promiseId:first.resultId,result:{ok:false,_aionSession:'current-document'}});assert.equal(current.timers.size,0);
 for(const payload of [null,undefined,1,'snapshot',[]])await assert.rejects(current.api.request(payload),/Expected one request object/);
 // A stale completion cannot bypass the same 128-request bound or five-second deadline.
 const bounded=document('bounded-document'),waiting=[];for(let n=0;n<128;++n)waiting.push(bounded.api.request({operation:'snapshot'}).catch(error=>error.message));await assert.rejects(bounded.api.request({operation:'snapshot'}),/queue is full/);
 const timed=bounded.outgoing[0];bounded.complete({promiseId:timed.resultId,result:{ok:true,_aionSession:'obsolete-document'}});assert.equal(bounded.timers.size,128);bounded.timers.values().next().value();assert.equal(await waiting[0],'Native request timed out');
 const freed=bounded.api.request({operation:'hello'}),freedPacket=bounded.outgoing.at(-1);bounded.complete({promiseId:freedPacket.resultId,result:{ok:true,_aionSession:'bounded-document'}});assert.equal((await freed).ok,true,'Timeout restores one queue slot');
 bounded.close();assert.equal(bounded.timers.size,0);assert((await Promise.all(waiting)).slice(1).every(message=>message==='Editor closed'));
 const retry=current.api.request({operation:'snapshot'}),last=current.outgoing.at(-1);current.complete({promiseId:last.resultId,result:{ok:true,_aionSession:'current-document'}});assert.equal((await retry).ok,true);
 // The real 5000ms bridge deadline and the presentation model share one explicit
 // delivery contract: no reply after dispatch is UNKNOWN delivery, not a native
 // refusal. Firing the captured deadline exercises the actual product timer.
 const contract=document('transport-contract');
 const timedRequest=contract.api.request({operation:'fullPreset',action:'apply',track:0,name:'Voice (Lead)',generation:3});
 assert.equal(contract.outgoing.length,1,'exactly one invoke was dispatched');
 assert.equal(contract.timers.size,1,'exactly one five-second deadline is armed');
 const modelScope={window:{}};vm.runInNewContext(signalSource,modelScope);
 const Model=modelScope.window.AionFullPresetModel,settings=tag=>({signalChain:'CQBATFODVKZG',equalizer:{enabled:tag==='preset',values:[tag]},compressor:{enabled:false,values:[0]},drives:{},delay:{enabled:false,values:[0]},reverb:{enabled:false,values:[0]},dusk:{enabled:false,values:[0]},zigZ:{enabled:false,values:[0]},griz:{enabled:false,values:[0]},arp:{enabled:false,values:[0]}});
 const snapshot=patch=>({generation:3,audioReady:true,tracks:[{clearEpoch:4,...settings('preset')},{clearEpoch:9,...settings('other')}],fullPresets:[{name:'Voice (Lead)',available:true}],fullPresetPending:false,fullPresetRequest:0,fullPresetTarget:0,fullPresetGeneration:0,fullPresetTerminal:{present:false,request:0,target:0,generation:0,status:'idle',accepted:false,audioReady:false,callbackSerial:0},...patch});
 let modelNow=4999;const model=new Model({now:()=>modelNow});
 const intent=model.begin(0,'Voice (Lead)',snapshot());
 assert.equal(model.classify(0,snapshot()).phase,'submitting','before the 5000ms deadline the gesture is still submitting');
 contract.timers.values().next().value();
 const timeoutError=await timedRequest.catch(error=>error);
 assert.equal(timeoutError.message,'Native request timed out');
 assert.equal(timeoutError.aionTransport.code,'timeout');
 assert.equal(timeoutError.aionTransport.dispatched,true);
 assert.equal(timeoutError.aionTransport.requestId,contract.outgoing[0].resultId,'a dispatched timeout exposes the exact request identity');
 assert.equal(contract.outgoing.length,1,'a timeout never retries the invoke');
 let lateResolved=false;timedRequest.then(()=>lateResolved=true,()=>{});
 modelNow=5001;
 assert.equal(model.lostDelivery(intent,timeoutError.aionTransport.requestId),true);
 const unknown=model.classify(0,snapshot());
 assert.equal(unknown.phase,'unconfirmed','the real timeout is unknown delivery, not a refusal');
 assert.equal(unknown.requestId,0,'the bridge correlation id is not the native admission id');
 assert.equal(intent.transportId,contract.outgoing[0].resultId);
 assert.equal(modelScope.window.AionFullPresetStatusText(unknown),'unconfirmed — check state');
 contract.complete({promiseId:contract.outgoing[0].resultId,result:{ok:true,_aionSession:'transport-contract'}});await Promise.resolve();
 assert.equal(lateResolved,false,'a completion after the deadline cannot resolve the rejected promise');
 assert.equal(contract.timers.size,0);
 // A native terminal whose request number happens to equal the bridge transport id
 // is still not this request's identity and must never relabel current settings.
 const borrowed=snapshot({fullPresetTerminal:{present:true,request:contract.outgoing[0].resultId,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:7,settingsMatch:true,settings:settings('preset')}});
 assert.equal(model.classify(0,borrowed).phase,'unconfirmed');
 assert.equal(model.selectValue(0,borrowed),'');
 // A fresh explicit gesture gets its own admission identity and can complete.
 const nextIntent=model.begin(0,'Voice (Lead)',snapshot());
 assert.equal(model.setRequest(nextIntent,900),true);
 const nextReady=snapshot({fullPresetTerminal:{present:true,request:900,target:0,generation:3,status:'ready',accepted:true,audioReady:true,callbackSerial:8,settingsMatch:true,settings:settings('preset')}});
 assert.equal(model.classify(0,nextReady).status,'ready','a fresh explicit gesture can still complete');
 assert.equal(model.classify(0,nextReady).requestId,900);
 const exactValue=(64/127)*1.5,encoded=JSON.stringify({values:{amplitude:exactValue}});
 const precise=current.api.request({operation:'snapshot'}),precisePacket=current.outgoing.at(-1);
 current.complete({promiseId:precisePacket.resultId,result:{ok:true,_aionSession:'old-document',arp:'not JSON'}});assert.equal(current.timers.size,1,'Stale precision payload cannot affect current request');
 current.complete({promiseId:precisePacket.resultId,result:{ok:true,_aionSession:'current-document',arp:encoded,tracks:[{arp:encoded},{arp:{values:{time:.4}}}]}});
 const preciseReply=await precise;assert.equal(preciseReply.arp.values.amplitude,exactValue);assert.equal(preciseReply.tracks[0].arp.values.amplitude,exactValue);assert.equal(preciseReply.tracks[1].arp.values.time,.4,'Legacy object Arp remains supported');
 const delayValue=.12345678901234566,delayEncoded=JSON.stringify({values:{time:delayValue}});
 const preciseDelay=current.api.request({operation:'delay',action:'get',track:0}),delayPacket=current.outgoing.at(-1);
 current.complete({promiseId:delayPacket.resultId,result:{ok:true,_aionSession:'current-document',delay:delayEncoded,tracks:[{delay:delayEncoded}]}});
 const delayReply=await preciseDelay;assert.equal(delayReply.delay.values.time,delayValue);assert.equal(delayReply.tracks[0].delay.values.time,delayValue);
 const reverbValue=.12345678901234566,reverbEncoded=JSON.stringify({values:{volume:reverbValue}});
 const preciseReverb=current.api.request({operation:'reverb',action:'get',track:0}),reverbPacket=current.outgoing.at(-1);
 current.complete({promiseId:reverbPacket.resultId,result:{ok:true,_aionSession:'current-document',reverb:reverbEncoded,tracks:[{reverb:reverbEncoded}]}});
 const reverbReply=await preciseReverb;assert.equal(reverbReply.reverb.values.volume,reverbValue);assert.equal(reverbReply.tracks[0].reverb.values.volume,reverbValue);
 const duskEncoded=JSON.stringify({values:{grainMix:.12345678901234566}}),duskRequest=current.api.request({operation:'dusk',action:'get',track:0}),duskPacket=current.outgoing.at(-1);
 current.complete({promiseId:duskPacket.resultId,result:{ok:true,_aionSession:'current-document',dusk:duskEncoded,tracks:[{dusk:duskEncoded}]}});
 const duskReply=await duskRequest;assert.equal(duskReply.dusk.values.grainMix,.12345678901234566);assert.equal(duskReply.tracks[0].dusk.values.grainMix,.12345678901234566);
 const badDusk=current.api.request({operation:'dusk'}),badDuskPacket=current.outgoing.at(-1);current.complete({promiseId:badDuskPacket.resultId,result:{_aionSession:'current-document',dusk:'invalid'}});await assert.rejects(badDusk,/Invalid native Arp payload/);assert.equal(current.timers.size,0);
 const malformed=current.api.request({operation:'snapshot'}),bad=current.outgoing.at(-1);current.complete({promiseId:bad.resultId,result:{_aionSession:'current-document',arp:'not JSON'}});await assert.rejects(malformed,error=>{assert.equal(error.aionTransport.code,'reply');assert.equal(error.aionTransport.dispatched,true);return /Invalid native Arp payload/.test(error.message);});assert.equal(current.timers.size,0,'Malformed exact payload releases its slot immediately');
 const malformedDelay=current.api.request({operation:'delay'}),badDelay=current.outgoing.at(-1);current.complete({promiseId:badDelay.resultId,result:{_aionSession:'current-document',delay:'not JSON'}});await assert.rejects(malformedDelay,/Invalid native Arp payload/);assert.equal(current.timers.size,0,'Malformed Delay exact payload releases its slot immediately');
 const malformedReverb=current.api.request({operation:'reverb'}),badReverb=current.outgoing.at(-1);current.complete({promiseId:badReverb.resultId,result:{_aionSession:'current-document',reverb:'not JSON'}});await assert.rejects(malformedReverb,/Invalid native Arp payload/);assert.equal(current.timers.size,0,'Malformed Reverb exact payload releases its slot immediately');
 // Older WebKit paths keep correlation when randomUUID is unavailable.
 for(const crypto of [{getRandomValues:values=>{values.fill(0x1234abcd);return values;}},{}]){
  const fallback=document('fallback',crypto),first=fallback.api.request({operation:'hello'}),packet=fallback.outgoing[0],token=packet.params[0]._aionSession;assert.equal(typeof token,'string');assert(token.length>0&&token.length<=128);fallback.complete({promiseId:packet.resultId,result:{ok:true,_aionSession:token}});assert.equal((await first).ok,true);
  const second=fallback.api.request({operation:'hello'}),next=fallback.outgoing[1];assert.equal(next.params[0]._aionSession,token,'Document token stays stable across requests');fallback.complete({promiseId:next.resultId,result:{ok:true,_aionSession:token}});await second;
 }
 console.log('PASS: reused request ID after reload rejects obsolete completion and accepts current native response');
})().catch(error=>{console.error(error);process.exitCode=1;}).finally(()=>clearTimeout(watchdog));
