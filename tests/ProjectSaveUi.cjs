const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const {execFileSync}=require('node:child_process');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
(async()=>{
    let target;
    for(let n=0;n<120;++n){
        try{
            const list=await(await fetch('http://127.0.0.1:9235/json')).json();
            target=list.find(t=>t.type==='page'&&t.url.includes('juce.backend'));
            if(target)break;
        }catch{}
        await delay(250);
    }
    assert(target,'Native WebView2 project-save page not found');
    const ws=new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((r,j)=>{ws.addEventListener('open',r,{once:true});ws.addEventListener('error',j,{once:true});});
    let seq=0;const requests=new Map();
    ws.addEventListener('message',event=>{const reply=JSON.parse(event.data);if(reply.id&&requests.has(reply.id)){requests.get(reply.id)(reply);requests.delete(reply.id);}});
    const call=(method,params={})=>new Promise((resolve,reject)=>{
        const id=++seq;const timer=setTimeout(()=>{requests.delete(id);reject(Error('CDP timeout '+method));},15000);
        requests.set(id,reply=>{clearTimeout(timer);reply.error?reject(Error(JSON.stringify(reply.error))):resolve(reply.result);});
        ws.send(JSON.stringify({id,method,params}));
    });
    const evaluate=async expression=>{
        const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});
        assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));
        return r.result.value;
    };
    await call('Runtime.enable');
    await call('Emulation.setFocusEmulationEnabled',{enabled:true});
    const directory=process.env.AION_PROJECT_SAVE_UI_DIR;
    assert(directory,'AION_PROJECT_SAVE_UI_DIR is required');
    const archive=path.join(directory,'project-ui.aionp');
    for(let n=0;n<120;++n){
        const ready=await evaluate(`({cards:document.querySelectorAll('#loopContainer > div').length,
            save:document.getElementById('btnSaveProj')?.disabled===false,
            load:document.getElementById('btnLoadProj')?.disabled===false,
            name:document.getElementById('projectName')?.disabled===false})`);
        if(ready.cards===20&&ready.save&&ready.load&&ready.name)break;
        await delay(150);
    }
    const ready=await evaluate(`({cards:document.querySelectorAll('#loopContainer > div').length,
        save:document.getElementById('btnSaveProj')?.disabled===false,
        load:document.getElementById('btnLoadProj')?.disabled===false,
        name:document.getElementById('projectName')?.disabled===false})`);
    assert.equal(ready.cards,20,JSON.stringify(ready));
    assert(ready.save,'SAVE PROJ must be enabled');
    assert(ready.load,'LOAD PROJ must be enabled');
    assert(ready.name,'project name must be editable');
    // A stored take makes SAVE/LOAD and the confirmed replacement path cover
    // actual PCM instead of only an empty-project archive.
    const sourceWav=path.join(directory,'ui-source.wav');
    const wav=Buffer.alloc(44+8*2);
    wav.write('RIFF',0);wav.writeUInt32LE(wav.length-8,4);wav.write('WAVE',8);
    wav.write('fmt ',12);wav.writeUInt32LE(16,16);wav.writeUInt16LE(1,20);wav.writeUInt16LE(1,22);
    wav.writeUInt32LE(48000,24);wav.writeUInt32LE(48000*2,28);wav.writeUInt16LE(2,32);wav.writeUInt16LE(16,34);
    wav.write('data',36);wav.writeUInt32LE(16,40);
    [-2000,1000,0,3000,-3000,500,-500,2000].forEach((value,index)=>wav.writeInt16LE(value,44+index*2));
    fs.writeFileSync(sourceWav,wav);
    const loadReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});
        return AionNative.request({operation:'loadLoop',track:0,path:${JSON.stringify(sourceWav)},
            generation:s.generation,clearEpoch:s.tracks[0].clearEpoch,expiresAt:Date.now()+4000});})()`);
    assert(loadReply.ok&&loadReply.queued,'GUI fixture WAV load admitted: '+JSON.stringify(loadReply));
    let loaded=false,loadState=null;
    for(let n=0;n<200;++n){
        loadState=await evaluate(`AionNative.request({operation:'snapshot'})`);
        if(!loadState.loadBusy&&loadState.tracks[0].length===8){loaded=true;break;}
        await delay(50);
    }
    assert(loaded,'GUI fixture WAV load completed: '+JSON.stringify(loadState&&{loadBusy:loadState.loadBusy,
        loadStatus:loadState.loadStatus,length:loadState.tracks[0].length,generation:loadState.generation,
        clearEpoch:loadState.tracks[0].clearEpoch}));
    assert((await evaluate(`AionNative.request({operation:'renameLoop',track:0,name:'UI Take'})`)).ok,
        'GUI fixture take named');
    await evaluate(`(()=>{const field=document.getElementById('projectName');
        field.value='GUI Proyecto';field.dispatchEvent(new Event('input',{bubbles:true}));
        document.getElementById('btnSaveProj').click();return true;})()`);
    let status='';
    for(let n=0;n<200;++n){
        if(fs.existsSync(archive))break;
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        await delay(100);
    }
    assert(fs.existsSync(archive),'GUI SAVE created the injected .aionp destination; status='+status);
    let output='';
    for(let n=0;n<200;++n){
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        if(status.includes('Project saved'))break;
        await delay(100);
    }
    assert(status.includes('Project saved'),'GUI status reports the terminal save; status='+status);
    assert.equal(await evaluate(`document.getElementById('btnSaveProj').textContent.trim()`),'SAVE PROJ');
    output=execFileSync(process.env.AION_CLI_PYTHON,[path.resolve(__dirname,'ProjectSaveCliTests.py'),archive],{encoding:'utf8',timeout:30000});
    assert(output.includes('PASS project archive'),output);
    assert.equal(archive.includes('project-ui.aionp'),true);
    const clearReply=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});
        return AionNative.request({operation:'loop',track:0,action:'clearAll',value:0,
            generation:s.generation,expiresAt:Date.now()+4000});})()`);
    assert(clearReply.ok&&clearReply.queued,'GUI fixture pre-LOAD clear admitted: '+JSON.stringify(clearReply));
    for(let n=0;n<200;++n){
        const s=await evaluate(`AionNative.request({operation:'snapshot'})`);
        if(s.tracks.every(t=>t.length===0&&t.waveformId===0))break;
        await delay(50);
    }
    await evaluate(`document.getElementById('btnLoadProj').click()`);
    for(let n=0;n<600;++n){
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        if(status.includes('Project opened'))break;
        await delay(100);
    }
    assert(status.includes('Project opened'),'GUI LOAD reports the terminal open; status='+status);
    const waitLoadLabel=async label=>{
        let actual='';
        for(let n=0;n<200;++n){
            actual=await evaluate(`document.getElementById('btnLoadProj').textContent.trim()`);
            if(actual===label)return;
            await delay(50);
        }
        assert.fail('LOAD button did not settle at '+label+': '+actual);
    };
    await waitLoadLabel('LOAD PROJ');
    const plainOpened=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(plainOpened.tracks[0].length,8,'empty-session LOAD restores the stored take');
    assert.equal(plainOpened.tracks[0].name,'UI Take','empty-session LOAD restores the take name');
    assert(plainOpened.tracks[0].waveformId>0,'empty-session LOAD installs a clip identity');
    // D2b33: the same stopped session replaces only after a real WebView2
    // pointer confirmation naming the chosen archive. Cancel keeps it intact.
    const pointerClick=async selector=>{
        await evaluate(`document.querySelector(${JSON.stringify(selector)}).scrollIntoView({block:'center',behavior:'instant'})`);
        await delay(150);
        const r=await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});
            const b=e.getBoundingClientRect();
            return {x:b.x+b.width/2,y:b.y+b.height/2,disabled:e.disabled,
                hit:e.contains(document.elementFromPoint(b.x+b.width/2,b.y+b.height/2)),
                visible:getComputedStyle(e).display!=='none',
                viewport:{w:innerWidth,h:innerHeight},scrollY:scrollY};})()`);
        assert(!r.disabled&&r.hit&&r.visible,selector+' is not pointer-ready: '+JSON.stringify(r));
        await call('Page.bringToFront');
        await call('Input.dispatchMouseEvent',{type:'mouseMoved',x:r.x,y:r.y});
        await call('Input.dispatchMouseEvent',{type:'mousePressed',x:r.x,y:r.y,button:'left',buttons:1,clickCount:1});
        await delay(20);
        await call('Input.dispatchMouseEvent',{type:'mouseReleased',x:r.x,y:r.y,button:'left',buttons:0,clickCount:1});
    };
    const waitConfirmPanel=async()=>{
        let panel=null;
        for(let n=0;n<600;++n){
            panel=await evaluate(`(()=>{const p=document.getElementById('native-project-replace-confirm');
                const a=document.getElementById('native-project-replace-accept');
                const c=document.getElementById('native-project-replace-cancel');
                return p?{display:getComputedStyle(p).display,text:p.textContent,
                    enabled:a&&!a.disabled&&c&&!c.disabled,
                    button:document.getElementById('btnLoadProj')?.textContent.trim()}:null;})()`);
            if(panel&&panel.display!=='none'&&panel.enabled)break;
            await delay(50);
        }
        assert(panel&&panel.display!=='none','replacement confirmation panel must be visible: '+JSON.stringify(panel));
        assert(panel.text.includes('project-ui.aionp'),'confirmation names the chosen archive: '+panel.text);
        assert(panel.button==='CONFIRM REPLACE','LOAD button reports the confirmation state: '+panel.button);
    };
    const beforeReplace=await evaluate(`AionNative.request({operation:'snapshot'})`);
    await evaluate(`document.getElementById('btnLoadProj').click()`);
    await waitConfirmPanel();
    await evaluate(`(()=>{const b=document.getElementById('native-project-replace-accept');
        window.__replaceClicks=0;b.addEventListener('click',()=>window.__replaceClicks++);
        window.__pointerTrace=[];document.addEventListener('pointerdown',e=>window.__pointerTrace.push('down:'+(e.target.id||e.target.tagName)),true);
        document.addEventListener('click',e=>window.__pointerTrace.push('click:'+(e.target.id||e.target.tagName)),true);
        return true;})()`);
    await pointerClick('#native-project-replace-accept');
    await delay(150);
    const replaceTrace=await evaluate(`({clicks:window.__replaceClicks,trace:window.__pointerTrace})`);
    assert.equal(replaceTrace.clicks,1,'pointer REPLACE reaches the confirmation button: '+JSON.stringify(replaceTrace));
    await evaluate(`delete window.__replaceClicks`);
    for(let n=0;n<600;++n){
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        const hidden=await evaluate(`getComputedStyle(document.getElementById('native-project-replace-confirm')).display==='none'`);
        if(status.includes('Project opened')&&hidden)break;
        await delay(100);
    }
    assert(status.includes('Project opened'),'pointer REPLACE opens the archive; status='+status);
    await waitLoadLabel('LOAD PROJ');
    assert.equal(await evaluate(`getComputedStyle(document.getElementById('native-project-replace-confirm')).display`),'none');
    const afterReplace=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(afterReplace.tracks[0].name,beforeReplace.tracks[0].name,'replacement keeps the archive names');
    assert.equal(afterReplace.tracks[0].waveformId!==beforeReplace.tracks[0].waveformId,true,'replacement installs a fresh clip identity');
    const beforeCancel=await evaluate(`AionNative.request({operation:'snapshot'})`);
    await evaluate(`document.getElementById('btnLoadProj').click()`);
    await waitConfirmPanel();
    await pointerClick('#native-project-replace-cancel');
    for(let n=0;n<300;++n){
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        const hidden=await evaluate(`getComputedStyle(document.getElementById('native-project-replace-confirm')).display==='none'`);
        if(status.includes('Project open cancelled')&&hidden)break;
        await delay(100);
    }
    assert(status.includes('Project open cancelled'),'pointer CANCEL keeps the session; status='+status);
    const afterCancel=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(afterCancel.tracks[0].waveformId,beforeCancel.tracks[0].waveformId,'CANCEL preserves the clip identity');
    assert.equal(afterCancel.tracks[0].name,beforeCancel.tracks[0].name,'CANCEL preserves the name');
    ws.close();
    console.log('PASS trusted WebView2 project SAVE/LOAD plus pointer REPLACE/CANCEL: enabled #btnSaveProj/#btnLoadProj/#projectName, injected destinations, terminal save/open status, exact archive/hash inspection, stopped-session replacement confirmation and cancel preservation');
    // The CDP WebSocket may keep Node's event loop alive after close; all
    // assertions above are complete, so terminate the harness explicitly.
    process.exit(0);
})().catch(error=>{console.error(error);process.exit(1);});
