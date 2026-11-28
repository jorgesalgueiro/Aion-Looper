// Unchanged-JS K reference fixture. Reads the preserved Ascii-Looper source and
// compares its controls/presets/defaults to the native K contract. No browser
// audio or synthetic settings are used.
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict'),crypto=require('node:crypto');
const path=require('node:path');
const source=path.resolve(__dirname,'../.reference/Ascii-Looper/Modules/effects.js');
const text=fs.readFileSync(source,'utf8');
// Reused kernel bytes/notices remain pinned, including cross-platform checkout.
const vendor=path.resolve(__dirname,'../third_party/signalsmith-hilbert'),provenance=JSON.parse(fs.readFileSync(path.join(vendor,'PROVENANCE.json'),'utf8'));
for(const file of provenance.files)assert.equal(crypto.createHash('sha256').update(fs.readFileSync(path.join(vendor,file.file))).digest('hex').toUpperCase(),file.Hash);
const notice='third_party/notices/Signalsmith-Hilbert-0BSD.txt',root=path.resolve(__dirname,'..');
assert.deepEqual(fs.readFileSync(path.join(root,notice)),fs.readFileSync(path.join(vendor,'LICENSE.txt')));
for(const manifest of ['CMakeLists.txt','tools/PackageStandalone.ps1'])assert(fs.readFileSync(path.join(root,manifest),'utf8').includes(notice),'upstream notice is included in '+manifest);
const presetMatch=text.match(/const DUSK_PRESETS = (\{[\s\S]*?\n\});/);
assert(presetMatch,'DUSK_PRESETS block');
const presets=vm.runInNewContext('('+presetMatch[1]+')',{});
const defaultsMatch=text.match(/    dusk: \{([\s\S]*?)\n    \},/);
assert(defaultsMatch,'effects.dusk defaults');
const defaults=vm.runInNewContext('({'+defaultsMatch[1]+'})',{});
const kStart=text.indexOf("'K': { key: 'dusk'");assert(kStart>=0,'K definition');
const cStart=text.indexOf('controls: [',kStart);assert(cStart>=0,'K controls');
const cEnd=text.indexOf(']',cStart);assert(cEnd>cStart,'K controls end');
const controls=vm.runInNewContext('['+text.slice(cStart+'controls: ['.length,cEnd)+']',{});
const expectedNames=['default','shimmer-pad','ghost-choir','horror-drone','glitch-verb','deep-space','eerie-whisper','frozen-texture'];
const expectedPresets=[
 {time:1500,grainMix:.2,grainSize:.5,haunt:0,shimmer:0,verbMix:.4,panSpeed:0,panDepth:.8},
 {time:1400,grainMix:0,grainSize:.5,haunt:0,shimmer:.7,verbMix:.7,panSpeed:0,panDepth:.8},
 {time:980,grainMix:.3,grainSize:.8,haunt:413,shimmer:0,verbMix:.5,panSpeed:0,panDepth:.8},
 {time:2500,grainMix:0,grainSize:.9,haunt:200,shimmer:0,verbMix:.5,panSpeed:.1,panDepth:.8},
 {time:537,grainMix:.8,grainSize:.1,haunt:60,shimmer:.3,verbMix:.4,panSpeed:0,panDepth:.8},
 {time:4000,grainMix:.1,grainSize:.9,haunt:50,shimmer:.1,verbMix:.6,panSpeed:0,panDepth:.8},
 {time:700,grainMix:.15,grainSize:.6,haunt:300,shimmer:.4,verbMix:.55,panSpeed:.05,panDepth:.8},
 {time:3500,grainMix:.05,grainSize:.95,haunt:80,shimmer:.2,verbMix:.65,panSpeed:.02,panDepth:.6}
];
const keys=['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];
assert.deepEqual(Object.keys(presets),expectedNames,'preset names/order');
for(let i=0;i<expectedNames.length;++i){for(const k of keys)assert.equal(presets[expectedNames[i]][k],expectedPresets[i][k],expectedNames[i]+'.'+k);}
for(const k of keys)assert.equal(defaults[k],expectedPresets[0][k],'dusk default '+k);
assert.equal(controls.length,8,'eight K controls');
const labels=['Time','G.Mix','G.Size','Haunt','Shim','V.Mix','Pan Spd','Pan Dpt'];
const ranges=[[10,5000,10],[0,1,.01],[.01,1,.01],[0,880,1],[0,1,.01],[0,1,.01],[0,5,.1],[0,1,.1]];
controls.forEach((c,i)=>{assert.equal(c.p,keys[i],'control key '+i);assert.equal(c.l,labels[i],'control label '+i);assert.deepEqual([c.min,c.max,c.step],ranges[i],'range '+i);});
assert.equal(controls[6].def,0,'pan speed zero default');assert.equal(controls[7].def,.8,'pan depth default');
const hash=file=>crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');
console.log('PASS Dusk reference fixture: exact 8 controls, 8 presets, fractional pan speeds, defaults, labels and ranges');
console.log('SHA256 effects.js '+hash(source));
console.log('SHA256 loopTracks.js '+hash(path.resolve(__dirname,'../.reference/Ascii-Looper/Modules/loopTracks.js')));
