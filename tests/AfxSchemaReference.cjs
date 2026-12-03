// SPDX-License-Identifier: AGPL-3.0-only
// Unchanged-reference .afx loader/registration/panel evidence.
//
// The real methods are sliced out of the unchanged reference effects.js and run
// with stubs only for DOM-free presentation, audio-worklet registration and
// prompt/alert surfaces. No reference JS or sample file is modified, and the
// deferred Harmony bundle is neither imported nor read here: every document in
// this fixture is small synthetic non-Harmony JSON.
const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict'),{spawnSync}=require('node:child_process');
const exe=process.argv[2];
assert(exe,'native test executable');
const source=fs.readFileSync(path.resolve(__dirname,'../.reference/Ascii-Looper/Modules/effects.js'),'utf8').replace(/\r\n/g,'\n');
function slice(startMarker,endMarker,label){
    const from=source.indexOf(startMarker);
    assert(from>=0,label+' start marker: '+startMarker);
    const to=source.indexOf(endMarker,from+startMarker.length);
    assert(to>from,label+' end marker: '+endMarker);
    return source.slice(from,to);
}
const loadCustomEffect=slice('    static async loadCustomEffect(input) {','    static async loadBundle(data) {','loadCustomEffect');
const loadBundle=slice('    static async loadBundle(data) {','    static exportBundle() {','loadBundle');
const registerCustomEffect=slice('    static async registerCustomEffect(fxData, skipPrompt = false) {','    static reveal(el) {','registerCustomEffect');
const createSlider=slice('        const createSlider = (label, idBase, min, max, step, val, onInput) => {','        // Helper to create Module','createSlider');
// The custom-effect branch sits inside a larger renderer, so take it up to the
// second `rendered.add(char);` (the first one is inside that branch).
const panelStart=source.indexOf('            // Check Custom Effects');
assert(panelStart>=0,'custom panel start marker');
const panelFirstAdd=source.indexOf('            rendered.add(char);',panelStart);
assert(panelFirstAdd>panelStart,'custom panel branch terminator');
const panelSecondAdd=source.indexOf('            rendered.add(char);',panelFirstAdd+1);
assert(panelSecondAdd>panelFirstAdd,'custom panel loop terminator');
const customPanel=source.slice(panelStart,panelSecondAdd);
assert.ok(loadCustomEffect.includes('Unrecognized .afx format'),'reference loader text retained');
assert.ok(registerCustomEffect.includes('No free effect codes available'),'reference registration text retained');
assert.ok(customPanel.includes('paramDef.min'),'reference panel reads min/max/step');

const panelFactory=new Function('return (function(state,paramsSrc,char){'+
    'const modules=[];'+
    'const createModule=(title,color,html,key)=>{modules.push({title,color,html,key});return null;};'+
    'const container={appendChild(){}};'+
    createSlider+'\n'+
    'function renderCustom(char){const rendered=new Set();\n'+customPanel+'\n}\n'+
    'renderCustom(char);return modules;})')();

const buildLoader=new Function('state','FACTORY_EFFECTS','effects','InputManager','DroneSynth','UIManager',
    'confirm','prompt','alert','Log','window','Blob','URL','btoa','unescape',
    'class Loader {'+loadCustomEffect+'\n'+loadBundle+'\n'+registerCustomEffect+'}\nreturn Loader;');

const FACTORY_NAMES=['reverb','delay','distortion','fuzz','overdrive','machineReverb','compressor',
    'arpDelay','dusk','harmony','griz','zigZ','eq'];
function setup(){
    const ui={confirmAnswer:true,confirm:[],prompt:[],promptAnswer:'',alert:[],log:[],refresh:0,rendered:0};
    const state={customEffects:{},loops:[{params:{},effects:{}}],fxPresets:{},globalPresets:{},
        audioContext:{audioWorklet:{addModule:async url=>{state.added.push(url);}}}};
    state.added=[];
    const factory={},effects={};
    for(const name of FACTORY_NAMES){factory[name]={};effects[name]={};}
    const InputManager={masterParams:{},masterEffectsState:{}};
    const DroneSynth={instances:[{fxParams:{},fxState:{}}]};
    const window={location:{protocol:'https:'},DroneSynth};
    const UIManager={renderLoops(){ui.rendered++;}};
    const Loader=buildLoader(state,factory,effects,InputManager,DroneSynth,UIManager,
        message=>{ui.confirm.push(message);return ui.confirmAnswer;},
        message=>{ui.prompt.push(message);return ui.promptAnswer;},
        message=>ui.alert.push(message),
        {error:(...args)=>ui.log.push(args)},
        window,
        class Blob{constructor(parts,options){this.parts=parts;this.options=options;}},
        {createObjectURL:()=> 'blob:reference-stub',revokeObjectURL(){}},
        value=>Buffer.from(value,'binary').toString('base64'),
        value=>value);
    Loader.renderEffectsPanel=()=>{};
    Loader.renderChainLegend=()=>{};
    Loader.refreshPresetDropdowns=()=>{ui.refresh++;};
    return {Loader,state,factory,effects,InputManager,DroneSynth,ui};
}
function effect(overrides={}){
    return Object.assign({name:'Test Gain',code:'e',processorName:'ValidatorProcessor',color:'#0f0',
        parameters:[{name:'gain',label:'Gain',defaultValue:0.5,min:0,max:1,step:0.01},
            {name:'pan',defaultValue:0,minValue:-1,maxValue:1,step:0.1}],
        workletCode:'globalThis.__afxWorkletExecuted = true;'},overrides);
}
function bundle(effects,extras={}){
    return Object.assign({type:'ascii_looper_bundle',customEffects:effects},extras);
}
function planOf(document){
    const run=spawnSync(exe,['plan','QCTFODBVKAZGH','',''],{input:document,encoding:'utf8'});
    assert.equal(run.status,0,run.stderr);
    const result={kind:null,fx:[],libs:[],plan:null,err:null};
    for(const line of run.stdout.trim().split(/\r?\n/)){
        const parts=line.split('\t');
        if(parts[0]==='kind')result.kind=parts[1];
        else if(parts[0]==='fx')result.fx.push({id:parts[1],requested:parts[2],compat:parts[3],
            status:parts[4],assigned:parts[5],replaces:parts[6],params:parts[7]});
        else if(parts[0]==='lib')result.libs.push({name:parts[1],entries:Number(parts[2]),status:parts[3]});
        else if(parts[0]==='plan')result.plan={status:parts[1],publishable:parts[2]==='1'};
        else if(parts[0]==='err')result.err={code:parts[1],offset:Number(parts[2]),detail:parts[3]};
    }
    return result;
}
function defaultsOf(paramsText){
    const out={};
    for(const item of paramsText.split(';').filter(Boolean)){
        const [name,values]=item.split('=');
        out[name]=Number(values.split('/')[0]);
    }
    return out;
}

// --- Single-effect registration, state fan-out and panel markup ---
(async () => {
{
    const {Loader,state,factory,effects,InputManager,DroneSynth,ui}=setup();
    const definition=effect();
    await Loader.registerCustomEffect(definition);
    assert.equal(state.customEffects['Test Gain'].code,'E','reference stores the uppercase first code character');
    assert.equal(definition.code,'E','reference mutates the supplied definition');
    assert.deepEqual(effects['Test Gain'],{gain:0.5,pan:0},'effect defaults come from defaultValue');
    assert.deepEqual(factory['Test Gain'],{gain:0.5,pan:0},'factory defaults copied for double-click reset');
    assert.deepEqual(state.loops[0].params['Test Gain'],{gain:0.5,pan:0},'loop params seeded');
    assert.equal(state.loops[0].effects['Test Gain'],false,'imports default off');
    assert.deepEqual(InputManager.masterParams['Test Gain'],{gain:0.5,pan:0},'input-bus params seeded');
    assert.equal(InputManager.masterEffectsState['Test Gain'],false,'input-bus state defaults off');
    assert.deepEqual(DroneSynth.instances[0].fxParams['Test Gain'],{gain:0.5,pan:0},'drone params seeded');
    assert.equal(DroneSynth.instances[0].fxState['Test Gain'],false,'drone state defaults off');
    assert.equal(state.added.length,1,'worklet registered once');
    assert.ok(state.added[0].startsWith('blob:'),'non-file protocol uses a blob URL');
    assert.ok(!globalThis.__afxWorkletExecuted,'worklet source is never evaluated by the loader fixture');
    assert.deepEqual(ui.alert,['Effect Test Gain (E) loaded!'],'original success alert');
    assert.equal(ui.rendered,1,'loops render once');

    const modules=panelFactory(state,state.loops[0].params,'E');
    assert.equal(modules.length,1,'one custom module rendered for the code');
    const module=modules[0];
    assert.equal(module.title,'TEST GAIN (E)','uppercase title and assigned code');
    assert.equal(module.color,'#0f0','colored module');
    assert.match(module.html,/aria-label="Gain"[^>]*>/, 'label used when present');
    assert.match(module.html,/id="Test GainGain"/,'control id is name plus capitalized parameter');
    assert.match(module.html,/min="0" max="1" step="0.01" value="0.5"/,'min/max/step/value from the file');
    assert.match(module.html,/aria-label="pan"/,'missing label falls back to the parameter name');
    assert.match(module.html,/min="undefined" max="undefined" step="0.1" value="0"/,
        'minValue/maxValue are NOT read by the custom panel: literal undefined attributes prove the schema mismatch');
    assert.equal(panelFactory(state,state.loops[0].params,'Q').length,0,'no module for an unregistered code');

    const colorless=setup();
    await colorless.Loader.registerCustomEffect(effect({name:'Plain',code:'e',color:undefined}));
    const plain=panelFactory(colorless.state,colorless.state.loops[0].params,'E')[0];
    assert.equal(plain.color,'#fff','missing colour falls back to white');
}

// --- Validation order: bad definitions never reach worklet registration ---
{
    const {Loader,state,ui,effects}=setup();
    const bad=[
        ['missing name',effect({name:''}),/Invalid \.afx file format/],
        ['missing code',effect({code:''}),/Invalid \.afx file format/],
        ['missing processor',effect({processorName:''}),/Invalid \.afx file format/],
        ['missing worklet',effect({workletCode:''}),/Invalid \.afx file format/],
        ['reserved name',effect({name:'eq'}),/is reserved/],
        ['prototype reserved name',effect({name:'toString'}),/is reserved/],
        ['parameters not an array',effect({parameters:'gain'} ),/Invalid effect parameters/],
        ['duplicate parameters',effect({parameters:[{name:'gain',defaultValue:0},{name:'gain',defaultValue:1}]}),/Invalid or duplicate effect parameter/],
        ['prototype parameter name',effect({parameters:[{name:'toString',defaultValue:0}]}),/Invalid or duplicate effect parameter/],
        ['proto parameter name',effect({parameters:[{name:'__proto__',defaultValue:0}]}),/Invalid or duplicate effect parameter/],
        ['empty parameter name',effect({parameters:[{name:'',defaultValue:0}]}),/Invalid or duplicate effect parameter/],
        ['numeric parameter name',effect({parameters:[{name:5,defaultValue:0}]}),/Invalid or duplicate effect parameter/]
    ];
    for(const [label,definition,pattern] of bad){
        await assert.rejects(()=>Loader.registerCustomEffect(definition),pattern,label);
    }
    assert.equal(state.added.length,0,'no worklet registration before validation');
    assert.deepEqual(Object.keys(state.customEffects),[],'no effect registered by failed definitions');
    assert.deepEqual(Object.keys(state.loops[0].params),[],'no parameter state from failed definitions');

    const nullParameters=effect({name:'No Controls',code:'e',parameters:null});
    await Loader.registerCustomEffect(nullParameters);
    assert.deepEqual(nullParameters.parameters,[],'null parameters normalize to an empty list');
    assert.deepEqual(effects['No Controls'],{},'no controls means no parameter defaults');

    const failing=setup();
    failing.state.audioContext.audioWorklet.addModule=async()=>{throw new Error('worklet boom');};
    const originalConsoleError=console.error;
    console.error=()=>{}; // the reference logs the injected failure; keep evidence in the assertion only
    try{
        await assert.rejects(()=>failing.Loader.registerCustomEffect(effect()),/Failed to load worklet for Test Gain: worklet boom/);
    }finally{
        console.error=originalConsoleError;
    }
    assert.deepEqual(Object.keys(failing.state.customEffects),[],'failed worklet leaves state unregistered');
    assert.equal(failing.effects['Test Gain'],undefined,'failed worklet leaves defaults untouched');
    assert.equal(failing.ui.alert.length,0,'no success alert after failure');
    assert.equal(failing.ui.log.length,0,'registerCustomEffect failure is thrown to the caller');
    void ui;
}

// --- Overwrite prompt and code-conflict prompt paths ---
{
    const {Loader,state,ui}=setup();
    const first=effect({name:'Kept',code:'e',parameters:[{name:'gain',defaultValue:0.5,min:0,max:1,step:0.01}]});
    await Loader.registerCustomEffect(first);
    assert.equal(state.added.length,1);
    const replacement=effect({name:'Kept',code:'e',parameters:[{name:'gain',defaultValue:0.25,min:0,max:1,step:0.01}]});
    ui.confirmAnswer=false;
    await Loader.registerCustomEffect(replacement);
    assert.equal(state.added.length,1,'declined overwrite registers nothing');
    assert.equal(state.customEffects.Kept.parameters[0].defaultValue,0.5,'declined overwrite keeps the old state');
    ui.confirmAnswer=true;
    await Loader.registerCustomEffect(replacement);
    assert.equal(state.added.length,2,'accepted overwrite registers the new worklet');
    assert.equal(state.customEffects.Kept.parameters[0].defaultValue,0.25,'accepted overwrite replaces the definition');

    // Interactive single-effect code conflict: prompt decides.
    ui.promptAnswer='x';
    await Loader.registerCustomEffect(effect({name:'Prompted',code:'q'}));
    assert.equal(state.customEffects.Prompted.code,'X','prompted replacement letter used');
    assert.equal(ui.prompt.length,1,'prompt shown for a single-effect conflict');
    assert.match(ui.prompt[0],/Effect code 'Q' is already in use/,'original prompt text');
    const before=state.added.length;
    ui.promptAnswer='';
    await Loader.registerCustomEffect(effect({name:'Cancelled',code:'q'}));
    assert.equal(state.added.length,before,'cancelled prompt registers nothing');
    assert.equal(state.customEffects.Cancelled,undefined,'cancelled prompt leaves no state');
    ui.promptAnswer='q';
    await Loader.registerCustomEffect(effect({name:'Still Used',code:'q'}));
    assert.equal(state.added.length,before,'still-used prompt registers nothing');
    assert.ok(ui.alert.includes('Code still in use. Aborting.'),'still-used alert text');
}

// --- Bundle auto-letter assignment matches unchanged JS and native planning ---
{
    const {Loader,state,ui,effects}=setup();
    const definitions={};
    const members={Alpha:'q',Beta:'a',Gamma:'e'};
    for(const [name,code] of Object.entries(members))
        definitions[name]=effect({name,code,parameters:[{name:'gain',defaultValue:0.5,min:0,max:1,step:0.01}]});
    const document=bundle(definitions,{fxChainPresets:{'Chain A':'QC'}});
    await Loader.loadBundle(document);
    assert.deepEqual(Object.values(state.customEffects).map(fx=>fx.code),['E','I','J'],
        'bundle skipPrompt path auto-assigns the first free letters in order');
    assert.equal(state.added.length,3,'each bundle member registered');
    assert.equal(ui.refresh,1,'preset dropdowns refreshed once after the bundle');
    assert.equal(ui.rendered,4,'one loop render per member plus the bundle refresh');
    assert.ok(ui.alert.includes('Bundle loaded successfully!'),'original bundle alert');
    assert.deepEqual(state.fxPresets,{'Chain A':'QC'},'valid chain preset merged');

    const planned=planOf(JSON.stringify(document));
    assert.equal(planned.kind,'bundle');
    assert.equal(planned.fx.length,3,'native exposes the same candidate count');
    assert.deepEqual(planned.fx.map(fx=>fx.id),Object.keys(definitions),'candidate identity order matches');
    assert.deepEqual(planned.fx.map(fx=>fx.assigned),Object.values(state.customEffects).map(fx=>fx.code),
        'native planning assigns the same letters as the unchanged bundle path');
    for(const fx of planned.fx){
        assert.equal(fx.compat,'legacy_worklet','worklet source is legacy evidence, not native DSP');
        assert.equal(fx.status,'unsupported','native never calls a worklet-backed effect ready');
    }
    assert.equal(planned.plan.status,'unsupported');
    assert.equal(planned.plan.publishable,false,'native plan is not publishable without a native backend');
    for(let i=0;i<planned.fx.length;i++)
        assert.deepEqual(defaultsOf(planned.fx[i].params),effects[planned.fx[i].id],
            'native parameter defaults match unchanged JS defaults');
}

// --- Reference bundle membership is sequential/partial; native is all-or-nothing ---
{
    const {Loader,state,ui}=setup();
    const partial=bundle({
        First:effect({name:'First',code:'e',parameters:[{name:'gain',defaultValue:0.5,min:0,max:1,step:0.01}]}),
        Second:effect({name:'Second',code:'f',parameters:[{name:'gain',defaultValue:0},{name:'gain',defaultValue:1}]}),
        Third:effect({name:'Third',code:'i',parameters:[{name:'gain',defaultValue:0.25,min:0,max:1,step:0.01}]})
    });
    await assert.rejects(()=>Loader.loadBundle(partial),/Invalid or duplicate effect parameter/);
    assert.deepEqual(Object.keys(state.customEffects),['First'],
        'reference bundle keeps the member registered before the failure (partial loading)');
    assert.equal(ui.refresh,0,'reference bundle exits before its UI refresh on failure');
    assert.equal(ui.alert.length,0,'no success alert for a partially loaded bundle');
    const planned=planOf(JSON.stringify(partial));
    assert.equal(planned.err&&planned.err.code,'duplicate_parameter','native parse rejects the whole document');
    assert.equal(planned.fx.length,0,'native publishes no partial candidate set for a malformed bundle');
}

// --- loadCustomEffect file loop: per-file failure isolation and input reset ---
{
    const {Loader,state,ui}=setup();
    const files=[{name:'broken.afx',text:async()=>'{not json'},
        {name:'wrong.afx',text:async()=>JSON.stringify({hello:'world'})},
        {name:'good.afx',text:async()=>JSON.stringify(effect())}];
    const input={files,value:'chosen.afx'};
    await Loader.loadCustomEffect(input);
    assert.equal(ui.log.length,2,'each failed file is logged and the loop continues');
    assert.deepEqual(Object.keys(state.customEffects),['Test Gain'],'later good file still registers');
    assert.equal(input.value,'','file input is reset');
    const empty=setup();
    await empty.Loader.loadCustomEffect({files:[],value:'x'});
    assert.equal(empty.state.added.length,0,'empty file selection does nothing');
}

// --- Bundle library filtering: unchanged partial merge evidence ---
{
    const {Loader,state}=setup();
    Loader.EQ_PRESETS={Existing:{gain:1}};
    Loader.MACHINE_PRESETS={Existing:{room:1}};
    const document={type:'ascii_looper_bundle',
        fxChainPresets:{Good:'QC',Empty:'',Numeric:5},
        globalPresets:{Good:{chain:'QC',active:{eq:true},params:{}},
            MissingParams:{chain:'QC',active:{}},ArrayValue:[]},
        effectPresets:{eq:{New:{gain:0.5}},machineReverb:{New:{room:0.5}},
            mystery:{X:{}},arrayLib:[{x:1}]}};
    await Loader.loadBundle(document);
    assert.deepEqual(state.fxPresets,{Good:'QC'},'only valid string chain presets merged');
    assert.deepEqual(Object.keys(state.globalPresets),['Good'],'only structurally valid global presets merged');
    assert.deepEqual(Object.keys(Loader.EQ_PRESETS),['Existing','New'],'known effect library merged');
    assert.deepEqual(Object.keys(Loader.MACHINE_PRESETS),['Existing','New'],'machineReverb special target merged');
    assert.equal(Loader.MYSTERY_PRESETS,undefined,'unknown effect library silently skipped by the reference');
    assert.equal(Loader.ARRAYLIB_PRESETS,undefined,'array library silently skipped by the reference');
    const native=planOf(JSON.stringify(document));
    assert.ok(native.err&&['invalid_type','invalid_value'].includes(native.err.code),
        'native strictly rejects invalid chain preset records');
    assert.equal(native.fx.length,0,'native rejects the whole document rather than dropping records');
}

// --- Exhaustion follows the original 26-letter search ---
{
    const {Loader,state,ui}=setup();
    state.customEffects={};
    for(let i=0;i<26;++i)state.customEffects['Existing '+i]={name:'Existing '+i,
        code:String.fromCharCode(65+i),parameters:[],processorName:'P',workletCode:'x'};
    await assert.rejects(()=>Loader.loadBundle(bundle({New:effect({name:'New',code:'q'})})),
        /No free effect codes available/);
    assert.equal(state.customEffects.New,undefined,'exhausted code space registers nothing');
    void ui;
}

console.log('PASS unchanged .afx loader/registration/panel evidence: schema variants, reserved names, '+
    'prompts, bundle letter assignment, partial-vs-atomic loading, library filtering, native planning parity');
})().catch(error=>{console.error(error);process.exit(1);});
