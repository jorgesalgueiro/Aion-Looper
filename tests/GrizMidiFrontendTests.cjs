// SPDX-License-Identifier: AGPL-3.0-only
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm'),path=require('node:path');
const source=fs.readFileSync(path.join(__dirname,'../resources/native/midi.js'),'utf8');
let listener;const requests=[];
const context={window:{},document:{addEventListener:(kind,fn)=>{assert.equal(kind,'contextmenu');listener=fn;}},send:r=>{requests.push(r);return Promise.resolve({ok:true});},listDevices(){},notify:message=>assert.fail(message)};
vm.createContext(context);vm.runInContext(source,context);
const a=source.indexOf("    document.addEventListener('contextmenu'"),b=source.indexOf('    const kbd=',a);assert(a>=0&&b>a);vm.runInContext(source.slice(a,b),context);
for(const [prefix,base,parameters]of [['zigZ',167,['rate','depth','phase']],['griz',170,['rate','wave','depth','bias','drive','vcfMode','makeup','slewLimit','mix']]]){
 for(const [i,p]of parameters.entries()){
  const id=prefix+p[0].toUpperCase()+p.slice(1),target=base+i;
  assert.equal(context.window.AionMidiSliderTarget(id),target,id+' target');
  for(const shiftKey of [false,true]){let prevented=false;listener({target:{id},shiftKey,preventDefault(){prevented=true;}});assert(prevented);assert.deepEqual(JSON.parse(JSON.stringify(requests.pop())),{action:shiftKey?'clear':'learn',target});}
  const count=requests.length;listener({target:{id,disabled:true},preventDefault(){assert.fail('disabled learns');}});assert.equal(requests.length,count);
 }
 assert.equal(context.window.AionMidiSliderTarget(prefix+'Unknown'),-1);
}
console.log('PASS Z/G frontend MIDI targets, actual context-menu dispatch, clear and disabled guards');
