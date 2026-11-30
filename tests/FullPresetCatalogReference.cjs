const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict'),{execFileSync}=require('node:child_process');
const file=path.resolve(__dirname,'../.reference/Ascii-Looper/Modules/effects.js');const text=fs.readFileSync(file,'utf8');
const a=text.indexOf('const effects = {');const b=text.indexOf('const DEFAULT_GLOBAL_PRESETS = {');if(a<0||b<0)throw Error('effects block');
const ab=text.indexOf('{',a),ae=text.indexOf('\n};',ab)+2;const effectsObj=text.slice(ab,ae);
const pb=text.indexOf('{',b),pe=text.indexOf('\n};',pb)+2;const presetsObj=text.slice(pb,pe);
const sandbox={JSON};vm.createContext(sandbox);sandbox.effects=vm.runInContext('('+effectsObj+')',sandbox);vm.runInContext('this.__presets='+presetsObj+';',sandbox);
const effects=sandbox.effects,presets=sandbox.__presets;const names=Object.keys(presets);
const bits=['eq','compressor','reverb','dusk','delay','distortion','fuzz','overdrive','machineReverb','arpDelay','zigZ','griz','harmony'];
const effectIndex=Object.fromEntries(bits.map((k,i)=>[k,i]));
const flatten=p=>{const out=[];for(const [effect,obj] of Object.entries(p)){const e=effectIndex[effect];if(e===undefined||!obj||typeof obj!=='object'||Array.isArray(obj))continue;for(const [name,v] of Object.entries(obj)){if(v===null||typeof v==='object')continue;out.push([e,name,typeof v==='number'?v:(typeof v==='boolean'?(v?1:0):0),typeof v==='string'?v:'']);}}return out;};
const records=names.map(name=>{const p=presets[name];const safe=JSON.parse(JSON.stringify(effects));for(const k in p.params){if(safe[k]&&typeof safe[k]==='object')Object.assign(safe[k],p.params[k]);else safe[k]=p.params[k];}
 let mask=0;bits.forEach((k,i)=>{if(p.active&&p.active[k])mask|=1<<i;});
 return {name,chain:p.chain,active:p.active,mask,params:safe,fields:flatten(safe)};});
if(records.length!==21)throw Error('count '+records.length);
if(process.argv[2]==='verify'){const exe=process.argv[3];assert(exe,'native test executable');const lines=execFileSync(exe,['dump'],{encoding:'utf8'}).trim().split(/\r?\n/);assert.equal(lines.length,21,'native dump count');lines.forEach((line,i)=>{const [name,chain,mask,raw]=line.split('\t');assert.equal(name,records[i].name,'native name');assert.equal(chain,records[i].chain,'native chain');assert.equal(Number(mask),records[i].mask,'native active mask');assert.deepEqual(JSON.parse(raw),JSON.parse(JSON.stringify({active:records[i].active,params:records[i].params})),'native raw record '+name);});console.log('PASS full preset catalog reference: 21 exact merged records, chains, flags and raw parameter data');process.exit(0);}
const out=`// SPDX-License-Identifier: AGPL-3.0-only
// Generated from unchanged effects.js by FullPresetCatalogReference.cjs. Do not edit.
namespace full_preset_data {
`+records.map((r,i)=>`inline constexpr FullPresetField fields${i}[] = {`+r.fields.map(f=>`{${f[0]},"${f[1]}",${f[2]},"${f[3]}"}`).join(',')+`};`).join('\n')+`
inline constexpr FullPresetRecord records[] = {
`+records.map((r,i)=>` {"${r.name.replace(/"/g,'\\"')}","${r.chain}",0x${r.mask.toString(16)}u,R"FULLPRESET(${JSON.stringify({active:r.active,params:r.params})})FULLPRESET",fields${i},sizeof(fields${i})/sizeof(fields${i}[0])},`).join('\n')+`
};
inline constexpr std::size_t recordCount=std::size(records);
}
`;
const target=path.resolve(__dirname,'../source/core/FullPresetCatalogData.inc');fs.writeFileSync(target,out);console.log('wrote',target,records.length);
