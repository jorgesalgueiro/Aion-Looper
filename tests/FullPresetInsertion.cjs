// SPDX-License-Identifier: AGPL-3.0-only
// Real GUI and unchanged external CLI FULL PRESET adoption from a chain without C.
module.exports = async function fullPresetInsertion(c) {
    const { block, repo, sampleRate, identity, field, wait, stage, assert, fs, path,
        evaluate, key, click, enter, snapshot, until, cliOutcome,
        startCapture, stopCapture, writeWav, pageErrors } = c;
    const choose = async name => {
        const selector = '#loop-0 select[aria-label="Load Complete Loop FX Preset"]';
        const choice = await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)}),a=[...s.options].filter(o=>!o.disabled),i=a.findIndex(o=>o.value===${JSON.stringify(name)});return {i,n:a.length};})()`);
        assert(choice.i>=0, 'native catalog offers '+name);
        await click(selector);
        if(choice.i<=choice.n-1-choice.i){await key('Home','Home',36);for(let n=0;n<choice.i;++n)await key('ArrowDown','ArrowDown',40);}
        else{await key('End','End',35);for(let n=choice.n-1;n>choice.i;--n)await key('ArrowUp','ArrowUp',38);}
        await key('Tab','Tab',9);
    };
    const terminal = async (after, expectedId=null) => until(s => {
        const t=s.fullPresetTerminal;
        return !s.fullPresetPending&&t?.present&&t.request>after&&(expectedId===null||t.request===expectedId)&&
            t.target===0&&t.status==='ready'&&t.audioReady&&t.settingsMatch&&t.callbackSerial>0;
    }, 'own full-preset terminal');
    const apply = async (mode,name) => {
        const before=(await snapshot()).fullPresetTerminal?.request||0;
        if(mode==='gui'){await choose(name);return terminal(before);}
        const reply=cliOutcome('fullpreset','1','apply','--name',name);
        assert.equal(reply.applied,true,'CLI own adoption '+JSON.stringify(reply));
        return terminal(before,reply.requestId);
    };
    // Record a non-target witness sequentially; keep it stopped during captures.
    await click('#loop-action-1');await until(s=>s.tracks[1].state==='recording','witness recording');
    await wait(1200);await click('#loop-action-1');
    const seed=await until(s=>s.tracks[1].state==='stopped'&&s.tracks[1].length>24000,'witness committed');
    const witness=seed.tracks[1];
    const witnessKeys=['length','waveformId','undoCount','redoCount','signalChain','equalizer','compressor','arp','delay','reverb'];
    const witnessState=s=>Object.fromEntries(witnessKeys.map(k=>[k,s[k]]));
    const expectedWitness=witnessState(witness);
    const prepare = async () => {
        // CLI forces a real accepted command even when the GUI already says Clean.
        await apply('cli','Init / Clean');
        await enter(field,'Q');await until(s=>s.tracks[0].signalChain==='Q','C omitted');
        await wait(600);
        const s=await snapshot();assert.equal(s.tracks[0].state,'playing','source remains playing');
        assert.equal(s.tracks[0].compressorTransitions[0].active,false,'no old C tail');
    };
    const analyze = (label,capture,start,end) => {
        const a=start-capture.meta.startFrame,b=end-capture.meta.startFrame;
        assert(a>=480&&b+4800<capture.left.length,label+': whole transition inside capture');
        let peak=0,step=0,quiet=0,run=0;
        for(let n=0;n<capture.left.length;++n){
            const l=capture.left[n],r=capture.right[n];assert(Number.isFinite(l)&&Number.isFinite(r),label+': finite');
            peak=Math.max(peak,Math.abs(l),Math.abs(r));
            if(n>=a&&n<=b+4800){run=Math.min(Math.abs(l),Math.abs(r))<1e-4?run+1:0;quiet=Math.max(quiet,run);
                if(n>0)step=Math.max(step,Math.abs(l-capture.left[n-1]),Math.abs(r-capture.right[n-1]));}
        }
        const rms=(i,j)=>{let sum=0;for(let n=i;n<j;++n)sum+=capture.left[n]**2+capture.right[n]**2;return Math.sqrt(sum/(2*(j-i)));};
        const before=rms(a-480,a),after=rms(b,b+4800),floor=.35*Math.min(before,after);
        let minimum=Infinity;for(let n=a;n+240<=b+2400;n+=1)minimum=Math.min(minimum,rms(n,n+240));
        const failures=[];if(peak>1)failures.push('headroom');if(step>.25)failures.push('step');
        if(quiet>8)failures.push('gap');if(minimum<floor)failures.push('envelope');
        return {label,a,b,peak,step,quiet,before,after,minimum,floor,failures};
    };
    if (process.env.AION_FULL_PRESET_LIFECYCLE === '1') {
        return require('./FullPresetLifecycle.cjs')({ ...c, apply, prepare, witnessState, expectedWitness });
    }
    const results=[];
    for(const mode of ['gui','cli'])for(const replacement of (mode==='gui'?[false,true]:[false])){
        await prepare();const label=mode+(replacement?' replacement':' fresh insertion');
        const captureRequest=await startCapture(label);await wait(300);
        const first=await apply(mode,'Voice (Lead)'),observed=first;
        let second;
        if(replacement)second=await apply(mode,'Init / Clean');
        const firstTerminal={...first.fullPresetTerminal};
        const firstReceipt=observed.tracks[0].compressorTransitions.find(t=>t.request===firstTerminal.request&&t.direction===1&&t.total>0);
        assert(firstReceipt,label+': preset owns new C insertion receipt');
        assert.equal(firstTerminal.generation,captureRequest.generation,label+': generation');
        const commit=captureRequest.startFrame+(firstTerminal.callbackSerial-captureRequest.startCallbackSerial)*block;
        assert(Math.abs(firstReceipt.startFrame-commit)<=block,label+': C insertion belongs to committed callback');
        const secondCommit=second?captureRequest.startFrame+(second.fullPresetTerminal.callbackSerial-captureRequest.startCallbackSerial)*block:null;
        if(replacement){assert.equal(firstReceipt.active,true,label+': replacement requested during real glide');
            assert(second.fullPresetTerminal.request>firstTerminal.request,label+': newer exact request');}
        await wait(900);const endState=await snapshot();
        const actual=endState.tracks[0].compressorTransitions.find(t=>t.request===firstTerminal.request&&t.direction===1&&t.total>0);
        assert(actual,label+': insertion receipt retained');
        assert.equal(actual.active,false,label+': insertion terminal');
        if(replacement){
            assert.equal(actual.cancelled,true,label+': committed GUI replacement cancels old glide');
            assert(actual.endFrame<actual.startFrame+actual.total,label+': genuinely partial cancellation');
            assert(Math.abs(actual.endFrame-secondCommit)<=block,label+': cancellation belongs to second committed callback');
            assert.equal(second.fullPresetTerminal.generation,captureRequest.generation,label+': second generation');
        }
        else{assert.equal(actual.completed,true,label+': fresh insertion completes');assert.equal(actual.endFrame,actual.startFrame+actual.total,label+': exact endpoint');}
        const capture=await stopCapture(label,captureRequest);
        const end=replacement?Math.max(actual.endFrame,secondCommit)+240:actual.endFrame;
        const metrics=analyze(label,capture,actual.startFrame,end);stage(JSON.stringify(metrics));
        const name='d2b57-'+block+'-'+mode+(replacement?'-replace':'-insert');
        writeWav(path.join(repo,'build',name+'.wav'),capture);
        fs.writeFileSync(path.join(repo,'build',name+'.json'),JSON.stringify({block,mode,replacement,capture:capture.meta,captureRequest,correlation:{firstCommit:commit,secondCommit},
            first:firstTerminal,second:second?.fullPresetTerminal,firstReceipt,actual,metrics,listening:'not performed'},null,2));
        assert.deepEqual(metrics.failures,[],label+': audio quality/correctness checks');
        // Negative controls share precisely the same measured transition window.
        const mutate=()=>({meta:capture.meta,left:capture.left.slice(),right:capture.right.slice()});
        const drop=mutate(),at=metrics.a+Math.min(480,Math.floor((metrics.b-metrics.a)/2));
        for(let n=at;n<at+480;++n){drop.left[n]=drop.right[n]=0;}
        assert(analyze('negative gap',drop,actual.startFrame,end).failures.includes('gap'),'dropout control rejected');
        const spike=mutate();spike.left[at]+=2;
        assert(analyze('negative spike',spike,actual.startFrame,end).failures.includes('headroom'),'spike control rejected');
        assert.deepEqual(witnessState(endState.tracks[1]),expectedWitness,'non-target witness settings/PCM identity/history unchanged');
        assert.equal(endState.tracks[0].waveformId,identity.waveformId,'source identity unchanged');
        assert.equal(endState.tracks[0].length,identity.length,'source length unchanged');
        assert.equal(endState.tracks[0].undoCount,identity.undoCount,'source history unchanged');
        results.push(metrics);
    }
    assert.deepEqual(pageErrors,[],'no page exceptions');
    console.log('PASS D2b5.7 FULL PRESET missing-C insertion/replacement '+block+': GUI fresh/partial replacement and external CLI fresh insertion, '+results.length+' captures; CLI partial replacement not established; listening not performed.');
};
