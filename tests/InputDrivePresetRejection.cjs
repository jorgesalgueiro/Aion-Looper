// SPDX-License-Identifier: AGPL-3.0-only
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
const source=fs.readFileSync(process.env.AION_DRIVE_TEST_SOURCE||path.join(__dirname,'../resources/native/looper.js'),'utf8');
const extract=pattern=>{const match=source.match(pattern);assert(match,'production Drive controller source is present');return match[0];};
const declaration=extract(/        let inputFxSlot=[^\r\n]+/);
const render=extract(/        function showInputDriveSlot\([\s\S]*?\n        }\r?\n/);
const slotChange=extract(/        inputFxSlotSelect\.addEventListener\('change',[\s\S]*?\n        }\);/);
const presetChange=extract(/        inputDrivePreset\.addEventListener\('change',[\s\S]*?\n        }\);/);
const control=()=>({value:'',checked:false,textContent:'',listeners:{},addEventListener(k,fn){this.listeners[k]=fn;}});
function fixture(){
 const select=control(),preset=control(),document={activeElement:null};
 const names=['amount','shape','tone','volume','mix'];
 const controls=Object.fromEntries(names.map(name=>[name,control()]));
 const outputs=Object.fromEntries(names.map(name=>[name,control()]));
 const drive={slot:3,backend:'native:drive',enabled:true,preset:'tube-warmth',parameters:{amount:20,shape:.5,tone:3000,volume:.9,mix:.8}};
 const calls=[],handlers={send:async()=>({ok:false,error:'Mixer queue is full'})};
 const context={snapshot:{generation:7,mixer:{inputs:[{fxSlots:[drive]}]}},document,
  inputFxSlotSelect:select,inputDriveEnabled:control(),inputDrivePreset:preset,inputDriveControls:controls,inputDriveOutputs:outputs,
  inputDriveDefaults:{amount:40,shape:.5,tone:4000,volume:.8,mix:1},inputFxPresetSelection:'5',
  showInputFxPresetSelection(){},notify(){},refresh(){},
  sendMixer:async(...args)=>{calls.push(args);return handlers.send(...args);}};
 // Other effect renderers are outside this Drive-only test; retain the actual
 // slot-change code so new slot ownership is exercised without copying it.
 for(const match of slotChange.matchAll(/(showInput\w+Slot)\(/g))
  if(match[1]!=='showInputDriveSlot')context[match[1]]=()=>{};
 vm.createContext(context);
 vm.runInContext([declaration,render,slotChange,presetChange,'this.render=showInputDriveSlot;'].join('\n'),context);
 const slot=value=>{select.value=String(value);select.listeners.change();};
 const change=value=>{preset.value=value;return preset.listeners.change();};
 const poll=(name,generation=context.snapshot.generation)=>{
  context.snapshot={generation,mixer:{inputs:[{fxSlots:[{...drive,preset:name}]}]}};
  context.render(context.snapshot.mixer.inputs[0],Number(select.value),true);
 };
 slot(3);document.activeElement=preset;
 return {context,select,preset,document,drive,calls,handlers,slot,change,poll};
}
const deferred=()=>{let resolve;const promise=new Promise(done=>{resolve=done;});return {promise,resolve};};
async function run(){
 {
  const f=fixture();await f.change('console-slam');
  assert.equal(f.preset.value,'tube-warmth','a rejected Drive preset restores native selection even while focused');
  assert.equal(f.document.activeElement,f.preset,'restoring selection never steals focus');
  assert.deepEqual(JSON.parse(JSON.stringify(f.calls[0])),[{slot:3,backend:'native:drive',preset:'console-slam'},false,'fx']);
  f.handlers.send=async()=>({ok:true});await f.change('console-slam');
  assert.equal(f.calls.length,2,'the same failed preset can be selected and sent again');
  f.poll('tube-warmth');assert.equal(f.preset.value,'console-slam','retry retains its optimistic selection while a poll is old');
 }
 {
  const f=fixture();await f.change('console-slam');f.poll('analog-edge');
  assert.equal(f.preset.value,'analog-edge','failed selection follows later authoritative polls even while focused');
  assert.equal(f.calls.length,1,'native restoration never emits another edit');
 }
 {
  const f=fixture(),old=deferred();let count=0;
  f.handlers.send=()=>++count===1?old.promise:Promise.resolve({ok:true});
  const pending=f.change('console-slam');await f.change('');await f.change('console-slam');
  old.resolve({ok:false});await pending;f.poll('tube-warmth');
  assert.equal(f.preset.value,'console-slam','an older failure cannot undo a newer retry of the identical preset');
 }
 {
  const f=fixture(),old=deferred();f.handlers.send=()=>old.promise;
  const pending=f.change('console-slam');f.slot(1);f.slot(3);f.preset.value='console-slam';
  old.resolve({ok:false});await pending;f.poll('tube-warmth');
  assert.equal(f.preset.value,'console-slam','leaving and returning to a slot invalidates the old failure owner');
 }
 {
  const f=fixture(),old=deferred();f.handlers.send=()=>old.promise;
  const pending=f.change('console-slam');f.poll('analog-edge',8);
  assert.equal(f.preset.value,'analog-edge','a new generation retires the old focused selection');
  f.preset.value='tape-saturate';old.resolve({ok:false});await pending;f.poll('analog-edge',8);
  assert.equal(f.preset.value,'tape-saturate','late old-generation failure cannot seize the new edit context');
 }
 {
  const f=fixture();f.handlers.send=async()=>({ok:true});await f.change('analog-edge');f.poll('tube-warmth');
  assert.equal(f.preset.value,'analog-edge','successful selection keeps normal focused-edit ownership');
  const before=f.calls.length;await f.change('');assert.equal(f.calls.length,before,'custom placeholder sends no request');
 }
 console.log('PASS: Drive preset rejection restores native state, same-choice retry, stale-poll recovery, newer intent, slot epoch and generation fencing');
}
run().catch(error=>{console.error(error);process.exitCode=1;});
