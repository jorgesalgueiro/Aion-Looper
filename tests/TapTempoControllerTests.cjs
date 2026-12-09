// SPDX-License-Identifier: AGPL-3.0-only
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const source=fs.readFileSync(path.join(__dirname,'../resources/native/looper.js'),'utf8');
const start=source.indexOf("        tapTempo.addEventListener('click',async event=>{");
const end=source.indexOf('\n        syncModes.forEach',start);
assert(start>=0&&end>start);
const resolver=source.match(/enqueue:\(track,arp,key\)=>scheduler.enqueue\(\(\)=>(.*),\{track,key:/)[1];
(async()=>{
 let resolve,reject;const notices=[],wait=Symbol('wait');
 const scope={timingRequests:0,arpTempoFence:0n,snapshot:{arpTempoSeen:'0',tracks:[{arpBusy:false}]},window:{AionCommandQueue:{wait}},
  tapTempo:{disabled:false,dataset:{},focus(){},addEventListener(_type,handler){this.handler=handler;}},
  document:{activeElement:null},timingControls:{syncBpm:{}},notify:message=>notices.push(message),
  rpc:()=>new Promise((yes,no)=>{resolve=yes;reject=no;})};
 vm.runInNewContext(source.slice(start,end),scope);
 const dispatch=()=>vm.runInNewContext(`((track,arp)=>${resolver})(0,{})`,scope);
 assert.equal(dispatch().action,'arp');
 let pending=scope.tapTempo.handler({preventDefault(){},stopPropagation(){}});
 assert.equal(scope.timingRequests,1);assert.equal(dispatch(),wait,'Arp waits while TAP reply is in flight');
 resolve({ok:true,status:'applied',bpm:120,arpTempoIntent:'9'});await pending;
 assert.equal(scope.timingRequests,0);assert.equal(scope.arpTempoFence,9n);
 assert.equal(dispatch(),wait,'Arp waits for audio-owned tempo acknowledgement');
 scope.snapshot.arpTempoSeen='9';assert.equal(dispatch().action,'arp','Arp resumes after the exact fence');
 pending=scope.tapTempo.handler({preventDefault(){},stopPropagation(){}});
 reject(Error('test transport failure'));await pending;
 assert.equal(scope.timingRequests,0);assert.equal(scope.tapTempo.disabled,false);
 assert.equal(scope.arpTempoFence,9n);assert.equal(notices.length,1);
 pending=scope.tapTempo.handler({preventDefault(){},stopPropagation(){}});
 resolve({ok:false,error:'native rejected'});await pending;
 assert.equal(scope.timingRequests,0);assert.equal(scope.tapTempo.disabled,false);assert.equal(notices.length,2);
 console.log('PASS TAP production handler: pending reply and native tempo fence gate actual Arp resolver; success/failure release ownership');
})().catch(error=>{console.error(error);process.exitCode=1;});
