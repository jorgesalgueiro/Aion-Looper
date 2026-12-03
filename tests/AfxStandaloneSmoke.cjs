// SPDX-License-Identifier: AGPL-3.0-only
// Real WebView2 + external CLI bridge smoke. Native processor tests own PCM.
const assert=require('node:assert/strict'),path=require('node:path');
const {execFileSync}=require('node:child_process');
const pause=ms=>new Promise(r=>setTimeout(r,ms));
let socket;
(async()=>{
 let page;
 for(let n=0;n<100&&!page;++n){
  try {const pages=await(await fetch('http://127.0.0.1:9234/json')).json();page=pages.find(p=>p.type==='page'&&p.url.includes('juce.backend'));} catch {}
  if(!page)await pause(150);
 }
 assert(page,'owned Standalone WebView');
 socket=new WebSocket(page.webSocketDebuggerUrl);
 await new Promise((resolve,reject)=>{socket.addEventListener('open',resolve,{once:true});socket.addEventListener('error',reject,{once:true});});
 let next=0;const waiting=new Map();
 socket.addEventListener('message',event=>{const reply=JSON.parse(event.data);waiting.get(reply.id)?.(reply);});
 const call=(method,params={})=>new Promise((resolve,reject)=>{
  const id=++next,timer=setTimeout(()=>{waiting.delete(id);reject(Error('CDP timeout'));},15000);
  waiting.set(id,result=>{clearTimeout(timer);waiting.delete(id);result.error?reject(Error(JSON.stringify(result.error))):resolve(result.result);});
  socket.send(JSON.stringify({id,method,params}));
 });
 const evaluate=async expression=>{
  const value=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});
  assert(!value.exceptionDetails,JSON.stringify(value.exceptionDetails));return value.result.value;
 };
 const rpc=object=>evaluate(`AionNative.request(${JSON.stringify(object)})`);
 const cli=(...args)=>JSON.parse(execFileSync(process.env.AION_CLI_PYTHON,
  [path.resolve(__dirname,'../tools/aion.py'),'--root',process.env.AION_CLI_DIR,...args],{encoding:'utf8',timeout:15000}));
 for(let n=0;n<100;++n){if(await evaluate(`typeof window.AionNative?.request==='function'`))break;await pause(100);}
 const initial=await rpc({operation:'snapshot'});
 assert(initial.ok&&initial.audioReady,'active native Standalone callback');
 assert((await rpc({operation:'setParameter',id:'masterGain',value:0})).ok);
 assert((await rpc({operation:'setParameter',id:'metronomeEnabled',value:0})).ok);
 assert((await rpc({operation:'setParameter',id:'metronomeVolume',value:0})).ok);
 assert.equal(cli('status').generation,initial.generation,'WebView and external CLI share the production processor');
 const document={id:'release.smoke.gain',name:'Release Smoke Gain',code:'E',nativeBackend:'aion.afx.stereo-gain.v1',
  processorName:'AfxStereoGainProcessor',parameters:[{name:'gain',label:'Gain',defaultValue:0.7,min:0,max:2,step:0.01},
   {name:'pan',label:'Pan',defaultValue:0,min:-1,max:1,step:0.01}]};
 const imported=await rpc({operation:'afx',action:'import',document:JSON.stringify(document),generation:initial.generation,expiresAt:Date.now()+4000});
 assert(imported.ok&&imported.afxStatus==='queued',JSON.stringify(imported));
 const wait=async predicate=>{let state;for(let n=0;n<100;++n){state=cli('status');if(predicate(state))return state;await pause(30);}assert.fail(JSON.stringify({frame:state.frame,afx:state.afx,afxValueStatus:state.afxValueStatus,afxPendingValue:state.afxPendingValue}));};
 await wait(s=>s.afx?.some(e=>e.id===document.id));
 const edit=cli('request',JSON.stringify({operation:'afx',action:'set',id:document.id,
  values:{gain:0.45,pan:-0.2},offset:30000,generation:initial.generation}));
 assert(edit.ok&&edit.afxStatus==='queued',JSON.stringify(edit));
 const settled=await wait(s=>!s.afxPendingValue&&s.afxValueStatus==='ready');
 const effect=settled.afx.find(e=>e.id===document.id);
 assert(Math.abs(effect.values.gain-0.45)<1e-6&&Math.abs(effect.values.pan+0.2)<1e-6);
 assert(settled.tracks.every(t=>t.state==='empty'),'no recording or transport side effects');
 const visible=await rpc({operation:'afx',action:'status'});
 assert.equal(visible.afxValueRevision,settled.afxValueRevision,'WebView sees the CLI edit receipt');
 console.log('PASS actual Standalone WebView2/CLI AFX import, scheduled edit, exact shared receipt, empty transport, muted output');
 socket.close();
})().catch(error=>{console.error(error);socket?.close();process.exitCode=1;});
