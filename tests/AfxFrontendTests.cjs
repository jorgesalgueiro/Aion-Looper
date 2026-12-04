// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the real control code across asynchronous admission/audio receipts.
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
module.exports=async()=>{
 class Element {
  constructor(){this.children=[];this.style={};this.dataset={};this.events=new Map();}
  append(...nodes){for(const node of nodes){node.parent=this;this.children.push(node);}}
  add(node){this.append(node);}
  remove(){if(this.parent)this.parent.children=this.parent.children.filter(n=>n!==this);}
  setAttribute(){}
  addEventListener(type,listener){this.events.set(type,listener);}
  get options(){return this.children;}
  replaceChildren(){this.children=[];}
 }
 const root=new Element(),find=(id,node=root)=>node.id===id?node:node.children.map(n=>find(id,n)).find(Boolean);
 const document={getElementById:id=>id==='fx-controls-container'?root:find(id),querySelector:()=>null,
  createElement:()=>new Element(),createTextNode:()=>new Element(),activeElement:null};
 const effect={id:'gain',name:'Gain',letter:'E',instance:1,color:'#fff',parameterList:[
  {name:'gain',min:0,max:2,default:1,step:.01},{name:'pan',min:-1,max:1,default:0,step:.01}],
  tracks:Array.from({length:20},()=>({enabled:true,values:{gain:1,pan:0}}))};
 const state={generation:3,audioReady:true,frame:128,hostTransport:{callbackFrame:64},afx:[effect],afxPendingValue:false,afxLastValueRequest:0};
 const calls=[],errors=[],scope={window:{addEventListener(){}},document,setTimeout,clearTimeout,
  Option:class extends Element {constructor(text,value){super();this.text=text;this.value=value;}}};
 vm.runInNewContext(fs.readFileSync(require.resolve('../resources/native/afx.js'),'utf8'),scope);
 const ui=scope.window.AionAfxUI({current:()=>state,generation:()=>state.generation,notify:e=>errors.push(e),
  rpc:async request=>{calls.push(request);state.afxPendingValue=true;return {ok:true,afxStatus:'queued',requestId:calls.length};}});
 const tick=()=>new Promise(resolve=>setImmediate(resolve));
 ui.update();
 const gain=find('native-afx-gain');document.activeElement=gain;
 const edit=value=>{gain.value=value;gain.events.get('input')();};
 const receipt=(id,status)=>{state.afxPendingValue=false;state.afxLastValueRequest=id;state.afxValueStatus=status;ui.update();};
 edit(1.2);await tick();
 assert.equal(calls.length,1);
 assert.equal(calls[0].offset,128,'UI leaves two callbacks of scheduling lead');
 ui.update();assert.equal(calls.length,1,'queued admission is not treated as an audio receipt');
 receipt(1,'past_deadline');await tick();
 assert.equal(calls.length,2,'a later explicit past-deadline receipt triggers a bounded retry');
 assert.equal(calls[1].values.gain,1.2);
 edit(1.6);edit(1.8);await tick();
 assert.equal(calls.length,2,'rapid edits coalesce while the exact prior receipt is outstanding');
 effect.tracks[0].values.gain=1.2;receipt(2,'ready');await tick();
 assert.equal(calls.length,3);assert.equal(calls[2].values.gain,1.8,'latest intended value follows acknowledgement');
 assert.equal(calls[2].track,0);
 effect.tracks[0].values.gain=1.8;receipt(3,'ready');await tick();
 for(let n=0;n<10;++n)ui.update();
 assert.equal(calls.length,3,'ready receipts do not resend an already applied edit');
 edit(.5);await tick();
 receipt(4,'past_deadline');await tick();receipt(5,'past_deadline');await tick();receipt(6,'past_deadline');await tick();
 assert.equal(calls.length,6,'retry budget is bounded, including asynchronous rejections');
 assert.equal(errors.length,1,'a terminal rejection remains visible instead of reporting success');
 console.log('PASS imported control receipt ownership, coalescing, scheduling lead and bounded retries');
};
