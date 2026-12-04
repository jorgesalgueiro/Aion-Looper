// SPDX-License-Identifier: AGPL-3.0-only
// Real production WebView/processor diagnostic. No physical audio device.
const assert=require('node:assert/strict'),fs=require('node:fs');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
let ws;
(async()=>{
 let page;for(let n=0;n<100&&!page;++n){try{page=(await(await fetch('http://127.0.0.1:9235/json')).json()).find(p=>p.type==='page'&&p.url.includes('juce.backend'));}catch{}if(!page)await delay(100);}
 assert(page,'native editor');ws=new WebSocket(page.webSocketDebuggerUrl);
 await new Promise((r,j)=>{ws.addEventListener('open',r,{once:true});ws.addEventListener('error',j,{once:true});});
 let next=0;const pending=new Map();
 ws.addEventListener('message',e=>{const r=JSON.parse(e.data);pending.get(r.id)?.(r);});
 const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++next,t=setTimeout(()=>{pending.delete(id);reject(Error(method+' timeout'));},15000);pending.set(id,r=>{clearTimeout(t);pending.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});ws.send(JSON.stringify({id,method,params}));});
 const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,returnByValue:true,awaitPromise:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
 for(let n=0;n<100;++n){if(await evaluate(`typeof window.AionNative?.request==='function'&&document.querySelectorAll('#loopContainer > div').length===20`))break;await delay(100);}
 const rpc=o=>evaluate(`AionNative.request(${JSON.stringify(o)})`);
 const s=await rpc({operation:'snapshot'});
 await rpc({operation:'setParameter',id:'masterGain',value:0});
 await rpc({operation:'setParameter',id:'metronomeVolume',value:0});
 const doc={name:'UI responsiveness fixture',code:'E',nativeBackend:'aion.afx.stereo-gain.v1',processorName:'AfxStereoGainProcessor',parameters:[{name:'gain',defaultValue:1,min:0,max:2,step:.01},{name:'pan',defaultValue:0,min:-1,max:1,step:.01}]};
 assert((await rpc({operation:'afx',action:'import',document:JSON.stringify(doc),generation:s.generation,expiresAt:Date.now()+4000})).ok);
 for(let n=0;n<100;++n){if((await rpc({operation:'snapshot'})).afxCount===1)break;await delay(50);}
 assert((await rpc({operation:'signalChain',action:'set',track:0,order:'QCATFODBVKZGH',generation:s.generation,expiresAt:Date.now()+4000})).ok);
 for(let n=0;n<100;++n){if(await evaluate(`!!document.getElementById('live-loop-0-harmony')`))break;await delay(50);}
 assert(await evaluate(`document.getElementById('live-loop-0-harmony')?.disabled===true`),'unported Harmony stays disabled when retained in a chain');
 assert((await rpc({operation:'signalChain',action:'set',track:0,order:'QEC',generation:s.generation,expiresAt:Date.now()+4000})).ok);
 for(let n=0;n<100;++n){if(await evaluate(`document.querySelector('#loop-0 [aria-label="Loop FX Chain"]')?.value==='QEC'`))break;await delay(100);}
 await delay(200);
 await evaluate(`(()=>{window.uiPerf={moves:0,frames:[],last:0,running:true};window.uiPerfObserver=new MutationObserver(records=>{for(const r of records)for(const n of r.addedNodes)if(n.nodeType===1)uiPerf.moves++;});for(const c of document.querySelectorAll('[id*="fx-container-"]'))uiPerfObserver.observe(c,{childList:true});const tick=t=>{if(!uiPerf.running)return;if(uiPerf.last)uiPerf.frames.push(t-uiPerf.last);uiPerf.last=t;requestAnimationFrame(tick);};requestAnimationFrame(tick);})()`);
 await call('Profiler.enable');await call('Profiler.start');await delay(3000);
 const {profile}=await call('Profiler.stop');
 const metrics=await evaluate(`(()=>{uiPerf.running=false;uiPerfObserver.disconnect();const f=uiPerf.frames;return {chainElementMoves:uiPerf.moves,animationFrames:f.length,meanFrameMs:f.reduce((a,b)=>a+b,0)/f.length,maxFrameMs:Math.max(...f)};})()`);
 const times=[];let bytes;
 for(let n=0;n<10;++n){const start=performance.now();const reply=await rpc({operation:'snapshot'});times.push(performance.now()-start);bytes=JSON.stringify(reply).length;}
 metrics.snapshotMeanMs=times.reduce((a,b)=>a+b,0)/times.length;
 metrics.snapshotBytes=bytes;
 const small=[];for(let n=0;n<10;++n){const start=performance.now();await rpc({operation:'afx',action:'status'});small.push(performance.now()-start);}
 metrics.smallRequestMeanMs=small.reduce((a,b)=>a+b,0)/small.length;
 metrics.topFunctions=profile.nodes.filter(n=>n.hitCount).sort((a,b)=>b.hitCount-a.hitCount).slice(0,8).map(n=>({name:n.callFrame.functionName,url:n.callFrame.url,hits:n.hitCount}));
 console.log(JSON.stringify(metrics,null,2));
 if(process.argv[2])fs.writeFileSync(process.argv[2],JSON.stringify(metrics,null,2));
 ws.close();
 if(process.env.AION_ASSERT_UI_STABLE==='1')assert.equal(metrics.chainElementMoves,0,'unchanged chain refresh must not reparent controls');
 if(process.env.AION_ASSERT_UI_STABLE==='1')assert(metrics.snapshotMeanMs<250,'native snapshot round trips must remain interactive');
})().catch(e=>{console.error(e);ws?.close();process.exitCode=1;});
