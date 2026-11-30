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
if(process.argv[2]==='verify'){
 const exe=process.argv[3];assert(exe,'native test executable');
 const hash=require('node:crypto').createHash('sha256').update(fs.readFileSync(file)).digest('hex');
 assert.equal(hash,'45f136f3006b75d54771bf5e59704bfa1e1cbc423b163b0894ff89765a1239cf','unchanged reference SHA256');
 const lines=execFileSync(exe,['dump'],{encoding:'utf8'}).trim().split(/\r?\n/);
 assert.equal(lines.length,21,'native dump count');
 lines.forEach((line,i)=>{const [name,chain,mask,raw]=line.split('\t');assert.equal(name,records[i].name,'native name');assert.equal(chain,records[i].chain,'native chain');assert.equal(Number(mask),records[i].mask,'native active mask');assert.deepEqual(JSON.parse(raw),JSON.parse(JSON.stringify({active:records[i].active,params:records[i].params})),'native raw record '+name);});

 // Exercise the actual unchanged merge/name handler, not just our extraction.
 const start=text.indexOf('    static applyGlobalPreset(targetId, presetName) {');
 const end=text.indexOf('    static saveGlobalPreset()',start);assert(start>=0&&end>start);
 const ctx={effects,state:{globalPresets:presets,loops:[],customEffects:{}},UIManager:{updateLoop(){}},alert(m){throw Error(m);}};
 vm.createContext(ctx);vm.runInContext('this.Manager=class {'+text.slice(start,end)+'};',ctx);
 for(const record of records)for(const name of ['', 'Loop 1','Loop ','Looping','loop 1','My Loop','Voz ñ 🎵']){
  const loop={name,state:'stopped',effects:Object.fromEntries(bits.map(k=>[k,true]))};ctx.state.loops[0]=loop;
  ctx.Manager.applyGlobalPreset(0,'GLOBAL:'+record.name);
  assert.deepEqual(JSON.parse(JSON.stringify(loop.params)),JSON.parse(JSON.stringify(record.params)),'actual safe merge '+record.name);
  assert.equal(loop.signalChain,record.chain,'actual chain normalization');
  assert.equal(loop.name,!name||name.startsWith('Loop ')?record.name:name,'actual name rule');
  for(const k of bits)assert.equal(loop.effects[k],Boolean(record.active[k]),'actual active flag '+k);
 }

 // Execute unchanged Griz graph construction with deliberately different stray
 // properties. Prove they are not read or passed to the worklet, unlike Dusk's
 // real grainSize. This replaces the earlier unsupported-field assumption.
 const loopSource=fs.readFileSync(path.resolve(__dirname,'../.reference/Ascii-Looper/Modules/loopTracks.js'),'utf8');
 const gs=loopSource.indexOf('    _createGriz(inputNode) {'),ge=loopSource.indexOf('    /**',gs);
 assert(gs>=0&&ge>gs);const graphMethod=loopSource.slice(gs,ge);
 function grizGraph(stray){
  const reads=[],nodes=[],wire={connect(){}};const p=new Proxy({...effects.griz,...stray},{get(obj,key){reads.push(key);return obj[key];}});
  const graphCtx={effects,state:{audioContext:{createGain(){const g={...wire,gain:{value:0}};nodes.push(g);return g;}}},AudioWorkletNode:class{constructor(context,name,options){assert.equal(name,'gristleizer-processor');this.options=options;this.connect=wire.connect;nodes.push(this);}}};
  vm.createContext(graphCtx);const graph=vm.runInContext('({'+graphMethod+'})',graphCtx);graph.loop={params:{griz:p}};graph._createGriz(wire);
  assert(!reads.some(k=>['grainSize','density','spread'].includes(k)),'no stray Griz reads');
  return JSON.parse(JSON.stringify({params:nodes[0].options.parameterData,gains:nodes.slice(1).map(n=>n.gain.value)}));
 }
 assert.deepEqual(grizGraph({grainSize:.05,density:.3,spread:.2}),grizGraph({grainSize:.95,density:99,spread:-8}),'stray fields cannot change reference graph');

 // Independent field/control ordering and units. EQ/Comp and Arp render values
 // cross Float32 boundaries; stored original Arp controls remain doubles.
 const controls=[
  ['lcFreq','lsFreq','lsGain','p1Freq','p1Gain','p1Q','p2Freq','p2Gain','p2Q','p3Freq','p3Gain','p3Q','p4Freq','p4Gain','p4Q','p5Freq','p5Gain','p5Q','p6Freq','p6Gain','p6Q','hsFreq','hsGain','hcFreq'],
  ['threshold','ratio','knee','attack','release','gain','mix'],
  ['volume','mix','duration','decay','damp','predelay'],
  ['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'],
  ['time','repetitions','damp','mix','panSpeed','panDepth','sync'],
  ['amount','shape','tone','volume','mix'],['gain','bias','tone','volume','mix'],['drive','','tone','volume','mix'],
  ['decay','damping','lowCut','predelay','mix','unmask'],
  ['time','repetitions','mix','stay','scale','sync','amplitude','range','humanize','panSpeed','panDepth'],
  ['rate','depth','phase'],['rate','wave','depth','bias','drive','vcfMode','makeup','slewLimit','mix']
 ];
 const classify=([e,n])=>e===12?3:e===8&&!['decay','mix','lowCut'].includes(n)?2:e===11&&['grainSize','density','spread'].includes(n)?1:0;
 const run=(bpm,seed,voicing)=>JSON.parse(execFileSync(exe,['compiled',String(bpm),String(seed),String(voicing)],{encoding:'utf8',maxBuffer:4*1024*1024}));
 let ready=0,decisions=0,fieldChecks=0;const report={referenceSha256:hash,entries:[],fields:[]};const unique=new Map();
 for(const [bpm,seed,voicing] of [[30,1,0],[73.25,891,1],[123.456789,4294967295,0],[300,42,1]]){
  const dump=run(bpm,seed,voicing);assert.equal(dump.length,21);assert.deepEqual(dump,run(bpm,seed,voicing),'deterministic all settings');
  dump.forEach((native,i)=>{
   const r=records[i];assert.equal(native.name,r.name);const blocked=Boolean(r.active.machineReverb);
   assert.equal(native.status,blocked?1:0,'audible-field readiness '+r.name);
   assert.deepEqual(native.fields.map(f=>f.slice(0,4)),JSON.parse(JSON.stringify(r.fields)),'actual compiler field data '+r.name);
   for(const field of native.fields){const [e,n,v,t,status,index]=field;assert.equal(status,classify(field),'field classification '+bits[e]+'.'+n);if(status===0&&n!=='room')assert.equal(index,controls[e].indexOf(n),'field control identity');unique.set(e+':'+n,{effect:bits[e],field:n,classification:['mapped','unused-by-reference','needs-decision','deferred'][status],units:status===0?'same as native control':'original data retained'});}
   if(bpm===30){if(blocked)++decisions;else ++ready;report.entries.push({name:r.name,status:blocked?'needs-decision':'ready',blockingEffect:blocked?'machineReverb':null,blockingFields:blocked?['feedback','warp','highCut']:[]});}
   if(blocked){assert.equal(native.blocking,'feedback','precise unsupported field');return;}
   assert.equal(native.blocking,'');assert.equal(native.chain,r.chain);assert.deepEqual(native.enabled,bits.map(k=>Number(Boolean(r.active[k]))));
   assert.deepEqual(native.ids,Array(13).fill(0),'no invented component preset identity');
   assert.equal(native.room,r.params.reverb.room);assert.equal(native.arpSeed,seed);assert.equal(native.arpVoicing,voicing);assert.equal(native.arpStoredVoicing,voicing);assert.equal(native.arpStoredEnabled,Number(Boolean(r.active.arpDelay)));
   for(const field of r.fields){const [e,n,v]=field;if(classify(field)!==0||n==='room')continue;const index=controls[e].indexOf(n);assert(index>=0);assert.equal(native.values[e][index],e<2?Math.fround(v):v,'compiled '+r.name+' '+bits[e]+'.'+n);++fieldChecks;}
   assert.deepEqual(native.values[8],[r.params.machineReverb.decay,12000,r.params.machineReverb.lowCut,.02,r.params.machineReverb.mix,.5],'inactive Machine mapped subset and documented native-only defaults');
   const a=r.params.arpDelay;assert.deepEqual(native.arpRender,[a.time,a.repetitions/11.1,a.mix,a.stay?1:0,a.scale,a.sync?1:0,bpm,a.amplitude,a.range,a.humanize,a.panSpeed,a.panDepth].map(Math.fround),'Arp render conversion from original doubles');
  });
 }
 assert.equal(ready,18);assert.equal(decisions,3);report.ready=ready;report.needsDecision=decisions;report.fields=[...unique.values()];report.fieldComparisons=fieldChecks;
 if(process.argv[4])fs.writeFileSync(process.argv[4],JSON.stringify(report,null,2)+'\n');
 console.log('PASS 21 raw/flattened records; actual reference merge/name/Griz graph; '+fieldChecks+' compiled-field comparisons, 18 ready/3 Machine decisions, BPM/seed/voicing/determinism');process.exit(0);
}
if(process.argv[2]!=='generate')throw Error('Use verify <native-executable> [report-path] or explicit generate');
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
