// SPDX-License-Identifier: AGPL-3.0-only
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
const source=fs.readFileSync(path.join(__dirname,'../resources/native/drive.js'),'utf8');
function makeDom(){
 const handlers={};
 const create=tag=>{
  const el={tagName:String(tag).toUpperCase(),children:[],style:{},dataset:{},listeners:{},id:'',className:'',textContent:'',value:'',checked:false,disabled:false,title:'',type:'',htmlFor:'',min:'',max:'',step:'',
   append(...nodes){for(const node of nodes){node.parentNode=el;el.children.push(node);}},
   appendChild(node){el.append(node);return node;},
   add(option){el.append(option);},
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
 win.AionMidiSliderEdit=class {
  constructor(element){this.element=element;}
  update(value,bound){if(!elementHeld(this.element)&&(bound||doc.activeElement!==this.element))this.element.value=value;}
 };
 function elementHeld(element){return !!element.held;}
 return {doc,win,handlers};
}
const controls=[['amount',40,0,100,1],['shape',.5,0,1,.01],['tone',4000,200,20000,100],['volume',.8,0,1.5,.01],['mix',1,0,1,.01]]
 .map(([name,initial,min,max,step])=>({name,initial,min,max,step}));
const driveState=(preset='tube-warmth',enabled=true,generation=7)=>({generation,mixer:{inputs:[{fxSlots:[{slot:3,backend:'native:drive',enabled,preset,parameters:{amount:20,shape:.5,tone:3000,volume:.9,mix:.8}}]}]}});
const deferred=()=>{let resolve;const promise=new Promise(done=>{resolve=done;});return {promise,resolve};};
async function settle(){for(let n=0;n<8;++n)await Promise.resolve();}
async function fixture(){
 const {doc,win,handlers}=makeDom();
 const mount=doc.createElement('div');
 const scope={window:win,document:doc,Option:function(text,value){return {textContent:String(text),value:String(value)};},console,Promise};
 vm.createContext(scope);vm.runInContext(source,scope);
 let snapshot=driveState();
 const calls=[];let reply=async()=>({ok:false,error:'Mixer queue is full'});
 const target={
  kind:'input',key:'drive',variant:{name:'distortion',code:'T',color:'yellow'},document:doc,
  id:name=>`native-input-0-fx-3-${name}`,mount,capabilities:{presets:true},
  label:()=>`Input 0 · FX 4 — DISTORTION (T)`,
  identity:s=>`${s.generation}:0:3:native:drive`,
  state:s=>{const fx=s.mixer.inputs[0].fxSlots.find(item=>item.slot===3&&item.backend==='native:drive');return fx?{enabled:fx.enabled,preset:fx.preset||'',values:{...fx.parameters}}:null;},
  ready:()=>true,
  dispatch:(action,data,key)=>{calls.push({action,data,key});return reply(action,data,key);},
  midiBound:()=>false,
  syncField:(element,changed,force)=>changed||force||doc.activeElement!==element,
  onEdit:()=>{}
 };
 const rpc=async request=>{
  assert.equal(request.operation,'drive');assert.equal(request.action,'get');
  return {ok:true,schema:1,controls,presets:['default','tube-warmth','analog-edge','console-slam','bit-crush','tape-saturate']};
 };
 const panel=scope.window.AionDrivePanel({target,rpc,current:()=>snapshot,notify(){}});
 await settle();
 const nodes=[];const walk=node=>{if(node.id)nodes.push(node);for(const child of node.children||[])walk(child);};walk(panel.module);
 const byId=name=>nodes.find(node=>node.id===`native-input-0-fx-3-${name}`);
 const preset=byId('sel_distortion'),amount=byId('distortionAmount');
 const fire=(element,type)=>element.listeners[type][0]();
 const change=async value=>{preset.value=value;fire(preset,'change');await settle();};
 const poll=(next,generation)=>{snapshot=generation===undefined?next:{...next,generation};panel.update();};
 return {doc,win,handlers,panel,target,preset,amount,calls,change,poll,setReply:fn=>{reply=fn;},getSnapshot:()=>snapshot};
}
async function run(){
 {
  const f=await fixture();
  f.doc.activeElement=f.preset;
  await f.change('console-slam');
  assert.equal(f.preset.value,'tube-warmth','a rejected Drive preset restores native selection even while focused');
  assert.equal(f.doc.activeElement,f.preset,'restoring selection never steals focus');
  assert.deepEqual(JSON.parse(JSON.stringify(f.calls[0])),{action:'preset',data:{preset:'console-slam'}});
  f.setReply(async()=>({ok:true}));
  await f.change('analog-edge');
  assert.equal(f.calls.length,2,'the same failed preset can be selected and sent again');
  f.poll(driveState('tube-warmth'));
  assert.equal(f.preset.value,'analog-edge','retry retains its optimistic selection while a poll is old');
 }
 {
  const f=await fixture();f.doc.activeElement=f.preset;
  await f.change('console-slam');f.poll(driveState('analog-edge'));
  assert.equal(f.preset.value,'analog-edge','failed selection follows later authoritative polls even while focused');
  assert.equal(f.calls.length,1,'native restoration never emits another edit');
 }
 {
  const f=await fixture(),old=deferred();let count=0;f.doc.activeElement=f.preset;
  f.setReply(()=>++count===1?old.promise:Promise.resolve({ok:true}));
  f.preset.value='console-slam';f.preset.listeners.change[0]();
  f.preset.value='';f.preset.listeners.change[0]();
  f.preset.value='console-slam';f.preset.listeners.change[0]();
  await settle();old.resolve({ok:false});await settle();
  f.poll(driveState('tube-warmth'));
  assert.equal(f.preset.value,'console-slam','an older failure cannot undo a newer retry of the identical preset');
 }
 {
  const f=await fixture(),old=deferred();f.setReply(()=>old.promise);
  f.preset.value='console-slam';f.preset.listeners.change[0]();
  await settle();f.poll(driveState('console-slam',true,8));
  old.resolve({ok:false});await settle();
  f.poll(driveState('tube-warmth',true,8));
  assert.equal(f.preset.value,'tube-warmth','a new generation retires the old focused selection');
  f.preset.value='analog-edge';f.preset.listeners.change[0]();
  old.resolve({ok:false});await settle();
  f.poll(driveState('tape-saturate',true,8));
  assert.equal(f.preset.value,'tape-saturate','late old-generation failure cannot seize the new edit context');
 }
 {
  const f=await fixture();f.setReply(async()=>({ok:true}));
  f.doc.activeElement=f.preset;
  await f.change('analog-edge');f.poll(driveState('tube-warmth'));
  assert.equal(f.preset.value,'analog-edge','successful selection keeps normal focused-edit ownership');
  const before=f.calls.length;await f.change('');
  assert.equal(f.calls.length,before,'custom placeholder sends no request');
  f.doc.activeElement=f.amount;
  f.amount.value='77';f.amount.listeners.input[0]();
  assert.equal(f.calls.at(-1).action,'set');
  assert.deepEqual(JSON.parse(JSON.stringify(f.calls.at(-1).data)),{values:{amount:77}});
  f.amount.held=true;f.amount.value='88';f.poll(driveState('console-slam'));
  assert.equal(Number(f.amount.value),88,'held input slider keeps its local value');
  f.doc.activeElement=null;f.amount.held=false;f.poll(driveState('console-slam'));
  assert.equal(Number(f.amount.value),20,'released input slider follows native state');
 }
 console.log('PASS: shared input Drive panel preset rejection restores native state, same-choice retry, stale-poll recovery, newer intent and generation fencing');
}
run().catch(error=>{console.error(error);process.exitCode=1;});
