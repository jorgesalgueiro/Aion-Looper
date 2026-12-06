// SPDX-License-Identifier: AGPL-3.0-only
// Real GUI STOP/STOP ALL/DEL and production host prepare/state-load boundaries.
module.exports = async function fullPresetLifecycle(c) {
    const { block, repo, identity, wait, stage, assert, fs, path, click, snapshot, until,
        apply, prepare, startCapture, stopCapture, writeWav, witnessState, expectedWitness, pageErrors } = c;
    const directory=path.join(repo,'build/windows/Release',`wav-export-${block}`);
    const ack = async (command,token='1') => {
        const file=path.join(directory,command+'-ack');try{fs.unlinkSync(file);}catch{}
        fs.writeFileSync(path.join(directory,command),token);
        for(let n=0;n<500;++n){try{if(fs.readFileSync(file,'utf8').trim()===token)return;}catch{}await wait(10);}
        assert.fail(command+': own host acknowledgement');
    };
    // Pin/export the actual immutable clip once; no source or DSP state is edited.
    const clipSerial=Date.now()%900000+1000;
    for(const name of ['clip-float.json','clip-float.bin'])try{fs.unlinkSync(path.join(directory,name));}catch{}
    fs.writeFileSync(path.join(directory,'clip-float-request'),JSON.stringify({track:0,serial:clipSerial}));
    let clipMeta;
    for(let n=0;n<600&&!clipMeta;++n){try{const m=JSON.parse(fs.readFileSync(path.join(directory,'clip-float.json'),'utf8'));if(m.serial===clipSerial)clipMeta=m;}catch{}if(!clipMeta)await wait(20);}
    assert(clipMeta?.wrote&&!clipMeta.rejected,'actual float source exported');
    assert.equal(clipMeta.waveformId,identity.waveformId,'source export identity');
    const bytes=fs.readFileSync(path.join(directory,'clip-float.bin'));
    assert.equal(bytes.length,clipMeta.frames*8,'exact float source size');
    const planes=new Float32Array(bytes.buffer,bytes.byteOffset,bytes.length/4),clipLength=clipMeta.frames;
    fs.writeFileSync(path.join(repo,'build',`d2b58-source-${block}.f32`),bytes);
    fs.writeFileSync(path.join(repo,'build',`d2b58-source-${block}.json`),JSON.stringify(clipMeta,null,2));
    const results=[];
    for(const action of ['stop','stop-all','load','prepare','clear']){
        let state=await snapshot();
        if(state.tracks[0].state==='stopped'){await click('#loop-action-0');await until(s=>s.tracks[0].state==='playing','source explicitly replayed');}
        await prepare();
        let saved;
        if(action==='load'){saved=String(Date.now()%900000+1000);await ack('state-save',saved);}
        const request=action==='prepare'?null:await startCapture(action);
        if(request)await wait(300);
        const adopted=await apply('gui','Voice (Lead)'),voice=adopted.fullPresetTerminal;
        const receipt=adopted.tracks[0].compressorTransitions.find(t=>t.request===voice.request&&t.active&&t.direction===1);
        assert(receipt,action+': actual preset glide active before boundary');
        assert(voice.audioReady&&voice.settingsMatch,action+': own adoption distinct from settling');
        if(action==='stop')await click('#loop-action-0');
        else if(action==='stop-all')await click('#native-stop-all');
        else if(action==='clear')await click('#loop-0 .loop-track-delete');
        else if(action==='load')await ack('state-load',saved);
        else await ack('reconfigure');
        const observed=await until(s=>{
            const t=s.tracks[0];
            if(action==='load')return t.state==='playing'&&t.signalChain==='Q'&&!t.compressor.enabled;
            if(action==='prepare')return s.generation!==adopted.generation&&t.state==='stopped';
            return t.state===(action==='clear'?'empty':'stopped');
        },action+': actual boundary state');
        const afterRequest=action==='prepare'?await startCapture(action+' new generation'):request;
        await wait(800);const final=await snapshot();const capture=await stopCapture(action,afterRequest);
        const actual=final.tracks[0].compressorTransitions.find(t=>t.request===voice.request&&t.total>0);
        if(action==='stop'||action==='load'){
            assert(actual?.cancelled&&!actual.active,action+': retained cancellation receipt');
            assert(actual.endFrame<receipt.startFrame+receipt.total,action+': genuinely cancelled during glide');
        }
        assert(!final.tracks[0].compressorTransitions.some(t=>t.active),action+': no revived transition');
        assert.deepEqual(witnessState(final.tracks[1]),expectedWitness,action+': non-target source/effect settings/history unchanged');
        const target=final.tracks[0];
        if(action==='clear'){assert.equal(target.length,0);assert.equal(target.undoCount,0);assert.equal(target.waveformId,0);assert.equal(target.name,'');}
        else{assert.equal(target.waveformId,identity.waveformId);assert.equal(target.length,identity.length);assert.equal(target.undoCount,identity.undoCount);}
        const late=action==='prepare'?0:observed.frame-capture.meta.startFrame+480;
        assert(late>=0&&late+24000<capture.left.length,action+': covers tail then half-second no-revival window');
        let latePeak=0,lateSum=0,peak=0,maxStep=0,dryError=0,dryFrames=0;
        for(let n=0;n<capture.left.length;++n){
            const l=capture.left[n],r=capture.right[n];assert(Number.isFinite(l)&&Number.isFinite(r),action+': finite stereo');
            peak=Math.max(peak,Math.abs(l),Math.abs(r));
            if(n>0)maxStep=Math.max(maxStep,Math.abs(l-capture.left[n-1]),Math.abs(r-capture.right[n-1]));
            if(action==='load'&&n>=late+2400){
                const phase=((observed.tracks[0].position+capture.meta.startFrame+n-observed.frame)%clipLength+clipLength)%clipLength;
                if(phase>256){ // Exclude the explicitly unmodeled native loop-boundary blend.
                    const expected=Math.fround(Math.SQRT1_2*Math.fround(.5*(planes[phase]+planes[clipLength+phase])));
                    dryError=Math.max(dryError,Math.abs(l-expected),Math.abs(r-expected));++dryFrames;
                }
            }
            if(n>=late){latePeak=Math.max(latePeak,Math.abs(l),Math.abs(r));lateSum+=l*l+r*r;}
        }
        let stopTail=null;
        if(['stop','stop-all','clear'].includes(action)){
            let last=-1;for(let n=0;n<capture.left.length;++n)if(capture.left[n]!==0||capture.right[n]!==0)last=n;
            const start=action==='stop'?actual.endFrame-capture.meta.startFrame:last-238;
            assert(start>0&&start+240<=late,action+': entire stop fade is captured before silence');
            assert(capture.meta.startFrame+start>=adopted.frame&&capture.meta.startFrame+start<=observed.frame,action+': fade belongs to the actual GUI boundary');
            let error=0;
            const from=[capture.left[start-1],capture.right[start-1]];
            assert(Math.max(...from.map(Math.abs))>1e-4,action+': nonzero output witnesses stop fade');
            for(let n=0;n<240;++n)for(const [ch,data] of [capture.left,capture.right].entries())
                error=Math.max(error,Math.abs(data[start+n]-from[ch]*(239-n)/240));
            assert(error<=1e-6,action+': smooth post-effect stop tail error '+error);
            stopTail={startFrame:capture.meta.startFrame+start,frames:240,error,from};
        }
        const rms=Math.sqrt(lateSum/(2*(capture.left.length-late)));
        if(action==='load'){
            assert(!target.compressor.enabled&&target.signalChain==='Q',action+': dry saved settings restored');
            assert(rms>.05&&rms<.10,action+': current dry program remains audible at its established level');
            assert(dryFrames>=12000&&dryError<=1e-6,action+': actual stored-clip dry output match '+dryError+' across '+dryFrames+' frames');
            if(final.fullPresetTerminal?.request===voice.request)assert.equal(final.fullPresetTerminal.settingsMatch,false,'historical preset does not claim restored settings');
        }else assert.equal(latePeak,0,action+': no output after bounded STOP/bridge tails');
        assert(peak<=1,action+': no full-scale overshoot');
        // A late injected stale source must be rejected by the same zero-output criterion.
        if(action!=='load'){
            const negative=capture.left.slice();negative[late+12000]=.1;
            let negativePeak=0;for(let n=late;n<negative.length;++n)negativePeak=Math.max(negativePeak,Math.abs(negative[n]));
            assert(negativePeak!==0,action+': revival negative control rejected');
        }
        const name=`d2b58-${block}-${action}`;
        writeWav(path.join(repo,'build',name+'.wav'),capture);
        const evidence={block,action,request:afterRequest,beforeGeneration:adopted.generation,afterGeneration:final.generation,
            voice,receipt,actual,stopTail,observedFrame:observed.frame,observedPosition:observed.tracks[0].position,capture:capture.meta,metrics:{late,latePeak,rms,peak,maxStep,dryError,dryFrames},
            target:{state:target.state,waveformId:target.waveformId,length:target.length,undoCount:target.undoCount},listening:'not performed'};
        fs.writeFileSync(path.join(repo,'build',name+'.json'),JSON.stringify(evidence,null,2));
        results.push(evidence.metrics);stage(action+' lifecycle '+JSON.stringify(evidence.metrics));
    }
    assert.deepEqual(pageErrors,[],'no page exceptions');
    console.log(`PASS D2b5.8 full-preset lifecycle ${block}: real GUI STOP/STOP ALL/DEL, production prepare/state load, five captures; listening not performed.`);
};
