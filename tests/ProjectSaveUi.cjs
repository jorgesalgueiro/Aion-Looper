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
    const savedManifestName=execFileSync(process.env.AION_CLI_PYTHON,['-c',
        'import json,sys,zipfile;print(json.loads(zipfile.ZipFile(sys.argv[1]).read("manifest.json"))["projectName"])',
        archive],{encoding:'utf8',timeout:30000}).trim();
    assert.equal(savedManifestName,'GUI Proyecto','freshly typed GUI text is the saved manifest name');
    assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).projectName,'GUI Proyecto',
        'successful named save publishes the native owner');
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
    assert.equal(plainOpened.projectName,'GUI Proyecto','empty-session LOAD adopts the manifest project name');
    let shownName='';
    for(let n=0;n<100;++n){
        shownName=await evaluate(`document.getElementById('projectName').value`);
        if(shownName==='GUI Proyecto')break;
        await delay(50);
    }
    assert.equal(shownName,'GUI Proyecto','the ASCII project-name input follows the accepted native name');
    // Active typing owns the field until its own change command is accepted; a
    // stale telemetry poll must not overwrite it.
    await evaluate(`(()=>{const f=document.getElementById('projectName');
        f.focus();f.value='Typed while focused';f.dispatchEvent(new Event('input',{bubbles:true}));return true;})()`);
    await delay(400);
    assert.equal(await evaluate(`document.getElementById('projectName').value`),'Typed while focused',
        'telemetry polling does not overwrite active typing');
    assert.equal((await evaluate(`AionNative.request({operation:'snapshot'})`)).projectName,'GUI Proyecto',
        'uncommitted typing does not change the native owner');
    await evaluate(`(()=>{const f=document.getElementById('projectName');
        f.dispatchEvent(new Event('change',{bubbles:true}));f.blur();return true;})()`);
    let typedName='';
    for(let n=0;n<100;++n){
        typedName=(await evaluate(`AionNative.request({operation:'snapshot'})`)).projectName;
        if(typedName==='Typed while focused')break;
        await delay(50);
    }
    assert.equal(typedName,'Typed while focused','the change command publishes the typed project name');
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
    const waitConfirmPanel=async(expected='project-ui.aionp')=>{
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
        assert(panel.text.includes(expected),'confirmation names the chosen archive: '+panel.text);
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
    assert.equal(afterReplace.projectName,'GUI Proyecto','replacement adopts the archive project name');
    // Keep a distinct accepted name while a replacement confirmation is cancelled.
    await evaluate(`(()=>{const f=document.getElementById('projectName');
        f.value='Cancel Keep';f.dispatchEvent(new Event('input',{bubbles:true}));
        f.dispatchEvent(new Event('change',{bubbles:true}));f.blur();return true;})()`);
    let cancelName='';
    for(let n=0;n<100;++n){
        cancelName=(await evaluate(`AionNative.request({operation:'snapshot'})`)).projectName;
        if(cancelName==='Cancel Keep')break;
        await delay(50);
    }
    assert.equal(cancelName,'Cancel Keep','replacement cancel fixture name accepted');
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
    assert.equal(afterCancel.projectName,'Cancel Keep','CANCEL preserves the current project name');
    // D2b35: one narrow actual WebView interaction for REOPEN LAST. The native
    // owner remembers only successful save/open paths; the control is disabled
    // with no choice and reuses the existing filename confirmation for a
    // nonempty stopped session. The C++ project test covers restart reading.
    const waitReopen=async()=>{
        let sawBusy=false,state=null;
        for(let n=0;n<600;++n){
            state=await evaluate(`AionNative.request({operation:'snapshot'})`);
            if(state.projectOpenBusy||state.projectOpenState==='awaitingReplace')sawBusy=true;
            if(sawBusy&&state.projectOpenState==='opened'&&!state.projectOpenBusy)return state;
            await delay(50);
        }
        return state;
    };
    for(let n=0;n<200;++n){
        const ready=await evaluate(`(()=>{const b=document.getElementById('btnReopenProj');
            return b?{text:b.textContent.trim(),disabled:b.disabled,title:b.title}:null;})()`);
        if(ready&&ready.text==='REOPEN LAST'&&!ready.disabled)break;
        await delay(50);
    }
    const reopenReady=await evaluate(`(()=>{const b=document.getElementById('btnReopenProj');
        return b?{text:b.textContent.trim(),disabled:b.disabled,title:b.title}:null;})()`);
    assert(reopenReady,'REOPEN LAST control exists');
    assert.equal(reopenReady.text,'REOPEN LAST');
    assert.equal(reopenReady.disabled,false,'REOPEN LAST is enabled after a successful save/open: '+JSON.stringify(reopenReady));
    assert(reopenReady.title.includes('project-ui.aionp'),'REOPEN LAST names the remembered archive: '+reopenReady.title);
    const recentPath=path.join(directory,'project-recent.json');
    assert(fs.existsSync(recentPath),'successful GUI work records bounded recent metadata');
    const recentDocument=JSON.parse(fs.readFileSync(recentPath,'utf8'));
    assert.equal(recentDocument.format,'aion-project-recent');
    assert.equal(recentDocument.version,1);
    assert.equal(path.resolve(recentDocument.path),path.resolve(archive),'recent metadata stores the saved archive path');
    assert(fs.existsSync(recentDocument.path),'recent metadata path exists');
    // Nonempty stopped session: the remembered archive still needs the explicit
    // filename confirmation before its PCM replaces the live session.
    await pointerClick('#btnReopenProj');
    await waitConfirmPanel();
    const reopenPanel=await evaluate(`document.getElementById('native-project-replace-text').textContent`);
    assert(reopenPanel.includes('project-ui.aionp'),'REOPEN LAST confirmation names the archive: '+reopenPanel);
    await pointerClick('#native-project-replace-accept');
    const reopenedState=await waitReopen();
    assert.equal(reopenedState.projectOpenState,'opened','confirmed REOPEN LAST completes: '+JSON.stringify(reopenedState));
    await waitLoadLabel('LOAD PROJ');
    assert.equal(reopenedState.tracks[0].length,8,'REOPEN LAST restores the stored take');
    assert.equal(reopenedState.tracks[0].name,'UI Take','REOPEN LAST restores the take name');
    assert.equal(reopenedState.projectName,'GUI Proyecto','REOPEN LAST adopts the archive project name');
    // Empty session: one click, no confirmation panel.
    const clearReopen=await evaluate(`(async()=>{const s=await AionNative.request({operation:'snapshot'});
        return AionNative.request({operation:'loop',track:0,action:'clearAll',value:0,
            generation:s.generation,expiresAt:Date.now()+4000});})()`);
    assert(clearReopen.ok&&clearReopen.queued,'REOPEN LAST fixture clear admitted: '+JSON.stringify(clearReopen));
    for(let n=0;n<200;++n){
        const view=await evaluate(`AionNative.request({operation:'snapshot'})`);
        if(view.tracks.every(t=>t.length===0&&t.waveformId===0))break;
        await delay(50);
    }
    await pointerClick('#btnReopenProj');
    const reopenedEmpty=await waitReopen();
    assert.equal(reopenedEmpty.projectOpenState,'opened','empty-session REOPEN LAST completes: '+JSON.stringify(reopenedEmpty));
    assert.equal(reopenedEmpty.tracks[0].length,8,'empty-session REOPEN LAST restores the take');
    assert.equal(await evaluate(`getComputedStyle(document.getElementById('native-project-replace-confirm')).display`),'none',
        'empty-session REOPEN LAST needs no confirmation');
    // D2b35: the adjacent FORGET control is visible/enabled only while the single
    // recent pointer exists. It clears that pointer without touching the archive
    // or the live session, and reopen becomes a clear refusal.
    for(let n=0;n<200;++n){
        const ready=await evaluate(`(()=>{const b=document.getElementById('btnForgetRecentProj');
            return b?{text:b.textContent.trim(),disabled:b.disabled,display:getComputedStyle(b).display}:null;})()`);
        if(ready&&ready.text==='FORGET'&&!ready.disabled)break;
        await delay(50);
    }
    const forgetReady=await evaluate(`(()=>{const b=document.getElementById('btnForgetRecentProj');
        return b?{text:b.textContent.trim(),disabled:b.disabled,display:getComputedStyle(b).display}:null;})()`);
    assert(forgetReady,'FORGET control exists beside REOPEN LAST');
    assert.equal(forgetReady.text,'FORGET');
    assert.equal(forgetReady.disabled,false,'FORGET is enabled while a recent project exists: '+JSON.stringify(forgetReady));
    assert.notEqual(forgetReady.display,'none','FORGET is visible while a recent project exists');
    const beforeForget=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(beforeForget.projectReopenAvailable,true,'recent pointer exists before FORGET');
    const archiveSizeBeforeForget=fs.statSync(archive).size;
    await pointerClick('#btnForgetRecentProj');
    let afterForget=null;
    for(let n=0;n<200;++n){
        afterForget=await evaluate(`AionNative.request({operation:'snapshot'})`);
        if(!afterForget.projectReopenAvailable)break;
        await delay(50);
    }
    assert.equal(afterForget.projectReopenAvailable,false,'FORGET clears reopen availability: '+JSON.stringify(afterForget));
    assert.equal(afterForget.projectReopenForgetOk,true,'FORGET reports success in the snapshot');
    assert(afterForget.projectReopenForgetStatus.includes('Forgot'),'FORGET publishes a clear status');
    assert.equal(afterForget.tracks[0].waveformId,beforeForget.tracks[0].waveformId,
        'FORGET preserves the live clip identity');
    assert.equal(afterForget.tracks[0].length,beforeForget.tracks[0].length,
        'FORGET preserves the live take length');
    assert(fs.existsSync(archive)&&fs.statSync(archive).size===archiveSizeBeforeForget,
        'FORGET never deletes or rewrites the archive');
    const afterForgetDocument=JSON.parse(fs.readFileSync(recentPath,'utf8'));
    assert.equal(afterForgetDocument.format,'aion-project-recent','FORGET keeps the versioned metadata document');
    assert.equal(afterForgetDocument.version,1,'FORGET keeps metadata version 1');
    assert.equal(afterForgetDocument.path,'','FORGET writes an empty recent choice');
    for(let n=0;n<200;++n){
        const hidden=await evaluate(`(()=>{const b=document.getElementById('btnForgetRecentProj');
            return {display:getComputedStyle(b).display,disabled:b.disabled};})()`);
        if(hidden.display==='none')break;
        await delay(50);
    }
    const forgetHidden=await evaluate(`(()=>{const b=document.getElementById('btnForgetRecentProj');
        return {display:getComputedStyle(b).display,disabled:b.disabled};})()`);
    assert.equal(forgetHidden.display,'none','FORGET hides when no recent project exists: '+JSON.stringify(forgetHidden));
    const reopenAfterForget=await evaluate(`AionNative.request({operation:'project',action:'reopen'})`);
    assert.equal(reopenAfterForget.ok,false,'reopen is refused after FORGET');
    assert(reopenAfterForget.error.toLowerCase().includes('recent'),
        'reopen refusal names the missing recent project: '+reopenAfterForget.error);
    // D2b36: a validated native autosave becomes an explicit RECOVER AUTOSAVE
    // action. It is never a recent-project choice and never auto-loads; a
    // nonempty stopped session reuses the filename confirmation, and CANCEL
    // preserves both the live session and the recovery archive.
    const recoveryDirectory=path.join(directory,'recovery');
    fs.mkdirSync(recoveryDirectory,{recursive:true});
    const recoveryArchive=path.join(recoveryDirectory,'recovery.aionp');
    fs.copyFileSync(archive,recoveryArchive);
    let recoverySnapshot=null;
    for(let n=0;n<600;++n){
        recoverySnapshot=await evaluate(`AionNative.request({operation:'snapshot'})`);
        if(recoverySnapshot.projectRecoveryAvailable)break;
        await delay(50);
    }
    assert(recoverySnapshot&&recoverySnapshot.projectRecoveryAvailable,
        'validated autosave recovery becomes available: '+JSON.stringify(recoverySnapshot&&{
            status:recoverySnapshot.projectRecoveryStatus,state:recoverySnapshot.projectAutosaveState}));
    assert.equal(recoverySnapshot.projectRecoveryFilename,'recovery.aionp',
        'recovery snapshot names the fixed archive');
    assert(recoverySnapshot.projectRecoveryDisplayName.length>0,
        'recovery snapshot exposes a bounded display name');
    const recoveryManual=await evaluate(`['en','es','pt'].map(language=>document.getElementById('native-hold-manual-'+language)?.textContent||'')`);
    assert(recoveryManual.length===3&&recoveryManual.every(text=>text.includes('RECOVER AUTOSAVE')&&text.includes('REOPEN LAST')),
        'Autosave recovery instructions must appear in all three native manuals: '+JSON.stringify(recoveryManual));
    let recoverReady=null;
    for(let n=0;n<200;++n){
        recoverReady=await evaluate(`(()=>{const b=document.getElementById('btnRecoverProj');
            return b?{text:b.textContent.trim(),disabled:b.disabled,display:getComputedStyle(b).display,title:b.title}:null;})()`);
        if(recoverReady&&!recoverReady.disabled&&recoverReady.display!=='none')break;
        await delay(50);
    }
    assert(recoverReady,'RECOVER AUTOSAVE control exists');
    assert.equal(recoverReady.text,'RECOVER AUTOSAVE');
    assert.equal(recoverReady.disabled,false,'RECOVER AUTOSAVE is enabled for a validated archive: '+JSON.stringify(recoverReady));
    assert.notEqual(recoverReady.display,'none','RECOVER AUTOSAVE is visible for a validated archive');
    const beforeRecoveryCancel=await evaluate(`AionNative.request({operation:'snapshot'})`);
    await pointerClick('#btnRecoverProj');
    await waitConfirmPanel('recovery.aionp');
    await pointerClick('#native-project-replace-cancel');
    for(let n=0;n<300;++n){
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        const hidden=await evaluate(`getComputedStyle(document.getElementById('native-project-replace-confirm')).display==='none'`);
        if(status.includes('Project open cancelled')&&hidden)break;
        await delay(100);
    }
    assert(status.includes('Project open cancelled'),'recovery CANCEL returns to the live session; status='+status);
    const afterRecoveryCancel=await evaluate(`AionNative.request({operation:'snapshot'})`);
    assert.equal(afterRecoveryCancel.tracks[0].waveformId,beforeRecoveryCancel.tracks[0].waveformId,
        'recovery CANCEL preserves the live clip identity');
    assert.equal(afterRecoveryCancel.tracks[0].name,beforeRecoveryCancel.tracks[0].name,
        'recovery CANCEL preserves the live take name');
    assert.equal(afterRecoveryCancel.projectName,beforeRecoveryCancel.projectName,
        'recovery CANCEL preserves the live project name');
    assert(fs.existsSync(recoveryArchive),'recovery CANCEL preserves the recovery archive');
    await pointerClick('#btnRecoverProj');
    await waitConfirmPanel('recovery.aionp');
    await pointerClick('#native-project-replace-accept');
    let recovered=null;
    for(let n=0;n<600;++n){
        recovered=await evaluate(`AionNative.request({operation:'snapshot'})`);
        if(recovered.projectOpenState==='opened'&&!recovered.projectOpenBusy)break;
        await delay(50);
    }
    assert.equal(recovered.projectOpenState,'opened','confirmed RECOVER AUTOSAVE opens the recovery archive');
    await waitLoadLabel('LOAD PROJ');
    assert.equal(recovered.tracks[0].length,8,'recovery open restores the stored take length');
    assert.equal(recovered.tracks[0].name,'UI Take','recovery open restores the stored take name');
    assert.equal(recovered.projectName,'GUI Proyecto','recovery open restores the archived project name');
    assert.equal(recovered.projectReopenAvailable,false,
        'the recovery archive is never added to the recent-project pointer');
    ws.close();
    console.log('PASS trusted WebView2 project SAVE/LOAD plus pointer REPLACE/CANCEL/REOPEN LAST/FORGET/RECOVER AUTOSAVE: enabled #btnSaveProj/#btnLoadProj/#btnReopenProj/#btnForgetRecentProj/#btnRecoverProj/#projectName, freshly typed manifest name, native name adoption/sync, typing versus stale telemetry, injected destinations, terminal save/open status, exact archive/hash inspection, stopped-session replacement confirmation and cancel/accept preservation, bounded recent metadata, confirmed/empty REOPEN LAST, explicit FORGET hiding, and validated autosave discovery with recovery CANCEL preserving the live session and recovery archive while confirmed recovery restores the take without becoming a recent project');
    // The CDP WebSocket may keep Node's event loop alive after close; all
    // assertions above are complete, so terminate the harness explicitly.
    process.exit(0);
})().catch(error=>{console.error(error);process.exit(1);});
