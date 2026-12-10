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
    await evaluate(`document.getElementById('btnLoadProj').click()`);
    for(let n=0;n<600;++n){
        status=await evaluate(`document.getElementById('native-status')?.textContent||''`);
        if(status.includes('Project opened'))break;
        await delay(100);
    }
    assert(status.includes('Project opened'),'GUI LOAD reports the terminal open; status='+status);
    assert.equal(await evaluate(`document.getElementById('btnLoadProj').textContent.trim()`),'LOAD PROJ');
    ws.close();
    console.log('PASS trusted WebView2 64 project SAVE/LOAD: enabled #btnSaveProj/#btnLoadProj/#projectName, injected destination, terminal save/open status, independent archive/hash inspection');
    // The CDP WebSocket may keep Node's event loop alive after close; all
    // assertions above are complete, so terminate the harness explicitly.
    process.exit(0);
})().catch(error=>{console.error(error);process.exitCode=1;});
