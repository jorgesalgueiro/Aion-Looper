// SPDX-License-Identifier: AGPL-3.0-only
// Actual CDP pointers/keys into the production editor and hardware-free audio
// processor, driving the ORIGINAL loop FULL PRESET selector. This is not
// OS/driver, physical MIDI or Linux WebKit acceptance. Two controlled
// transport seams are used and labelled: a held UI snapshot invoke and a held
// fullPreset completion. Both hold REAL requests; no native/DOM state is faked.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const wait=ms=>new Promise(r=>setTimeout(r,ms));let socket;
const block=Number(process.argv[2]||64);
const repo=path.resolve(__dirname,'..');
(async()=>{
    assert(process.env.AION_MOUSE_TEST_RUN,'Use tools/TestFullPresetUi.ps1 with its owned host');let target;const startupNotes=[];
    for(let n=0;n<600&&!target;++n){try{target=(await(await fetch('http://127.0.0.1:9235/json')).json()).find(t=>t.url.includes('juce.backend'));}catch(error){startupNotes.push(String(error?.message??error));}if(!target)await wait(100);}
    assert(target,'CDP target not found: '+JSON.stringify(startupNotes.slice(-3)));socket=new WebSocket(target.webSocketDebuggerUrl);await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});
    let serial=0;const replies=new Map(),errors=[];
    socket.addEventListener('message',e=>{const r=JSON.parse(e.data);if(r.method==='Runtime.exceptionThrown')errors.push(r.params.exceptionDetails);replies.get(r.id)?.(r);});
    const call=(method,params={})=>new Promise((resolve,reject)=>{const id=++serial,timer=setTimeout(()=>{replies.delete(id);console.log('CDP TIMEOUT',method,(params.expression||'').slice(0,160));reject(Error(method+' timeout'));},15000);replies.set(id,r=>{clearTimeout(timer);replies.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
    const evaluate=async expression=>{const r=await call('Runtime.evaluate',{expression,awaitPromise:true,returnByValue:true});assert(!r.exceptionDetails,JSON.stringify(r.exceptionDetails));return r.result.value;};
    const rpc=request=>evaluate(`AionNative.request(${JSON.stringify(request)})`),snapshot=()=>rpc({operation:'snapshot'});
    const until=async(predicate,label)=>{let s;for(let n=0;n<200;++n){s=await snapshot();if(predicate(s))return s;await wait(50);}assert.fail(label+': '+JSON.stringify({pending:s?.fullPresetPending,request:s?.fullPresetRequest,terminal:s?.fullPresetTerminal,errors}));};
    // A fast native transaction can reach its terminal before a pending poll is
    // observed; either exact identity is a valid admission observation.
    const observeTransaction=async target=>{
        for(let n=0;n<240;++n){const s=await snapshot();
            if(s.fullPresetPending&&s.fullPresetTarget===target)return {pending:true,state:s,request:s.fullPresetRequest};
            const t=s.fullPresetTerminal;
            if(t?.present&&t.target===target&&t.status==='ready')return {pending:false,state:s,request:t.request};
            await wait(25);}
        assert.fail('no admission/terminal for target '+target);
    };
    const untilDom=async(predicate,label)=>{for(let n=0;n<240;++n){if(await predicate())return;await wait(50);}assert.fail(label);};
    const rect=async selector=>{
        await evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw Error('Missing '+${JSON.stringify(selector)});e.scrollIntoView({block:'center',behavior:'instant'});})()`);
        await wait(120);
        return evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)}),r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2,disabled:!!e.disabled,hit:e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))};})()`);
    };
    const click=async (selector,button='left',modifiers=0)=>{const r=await rect(selector);assert(!r.disabled&&r.hit,selector+' blocked '+JSON.stringify(r));const down=call('Input.dispatchMouseEvent',{type:'mousePressed',x:r.x,y:r.y,button,modifiers,clickCount:1});await wait(20);const up=call('Input.dispatchMouseEvent',{type:'mouseReleased',x:r.x,y:r.y,button,modifiers,clickCount:1});await Promise.all([down,up]);};
    // #fx-tabs-container is shared: the original renderer rebuilds it and the
    // native equalizer appends its own Loop/input tabs, so "first .tab-btn" is
    // not a stable identity. Wait for the strip to settle, then click Loop 1 by
    // its label; if a rebuild no longer carries that native tab, the panel's own
    // Loop 1 EQ control is the remaining stable gesture.
    const clickLoopOne=async()=>{
        let previous=null,via='';
        for(let n=0;n<120&&!via;++n){
            const tabs=await evaluate(`[...document.querySelectorAll('#fx-tabs-container button')].map(b=>b.textContent+'|'+b.className)`);
            if(JSON.stringify(tabs)===previous&&tabs.some(t=>t.startsWith('Loop 1|'))){
                await evaluate(`(()=>{const b=[...document.querySelectorAll('#fx-tabs-container button')].find(b=>b.textContent==='Loop 1');b.dataset.fxLoopOne='';})()`);
                await click('#fx-tabs-container button[data-fx-loop-one]');
                await evaluate(`(()=>{const b=document.querySelector('#fx-tabs-container button[data-fx-loop-one]');if(b)delete b.dataset.fxLoopOne;})()`);
                via='Loop 1 tab';
            }
            previous=JSON.stringify(tabs);if(!via)await wait(50);
        }
        if(!via){await click('#loop-0-eq + span');via='Loop 1 EQ control';}
        return via;
    };
    const fxDiagnostics=async()=>{
        const s=await snapshot();
        const dom=await evaluate(`(()=>{const tabs=document.getElementById('fx-tabs-container'),controls=document.getElementById('fx-controls-container'),first=tabs?.querySelector('button');
            let hit=null;if(first){const r=first.getBoundingClientRect(),h=document.elementFromPoint(r.x+r.width/2,r.y+r.height/2);hit={rect:{x:r.x,y:r.y,width:r.width,height:r.height},target:h?{tag:h.tagName,text:h.textContent,className:h.className}:null};}
            return {title:document.getElementById('native-eq-title')?.textContent??null,
                tabs:tabs?[...tabs.querySelectorAll('button')].map(b=>b.textContent+'|'+b.className):null,
                controls:controls?[...controls.children].map(c=>({id:c.id,scope:c.dataset.fxScope??null,effect:c.dataset.effectKey??null})):null,first:hit};})()`);
        return {...dom,midi:{eqTrack:s.midi?.eqTrack,revision:s.midi?.revision},audioReady:s.audioReady,equalizerExists:!!s.tracks?.[0]?.equalizer};
    };
    await call('Runtime.enable');await call('Page.enable');await call('Emulation.setFocusEmulationEnabled',{enabled:true});await call('Page.bringToFront');
    const key=async(key,code,vk,modifiers=0)=>{await call('Input.dispatchKeyEvent',{type:'keyDown',key,code,windowsVirtualKeyCode:vk,modifiers});await call('Input.dispatchKeyEvent',{type:'keyUp',key,code,windowsVirtualKeyCode:vk,modifiers});};
    const enter=async(selector,text)=>{await click(selector);await key('a','KeyA',65,2);await call('Input.insertText',{text});await key('Tab','Tab',9);};
    const select=track=>`#loop-${track} select[aria-label="Load Complete Loop FX Preset"]`;
    const choosePreset=async(selector,name)=>{
        const presses=await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});const index=[...s.options].findIndex(o=>o.value===${JSON.stringify(name)});if(index<0||s.options[index].disabled)return -1;let count=0;for(let i=1;i<=index;++i)if(!s.options[i].disabled)++count;return count;})()`);
        assert(presses>=0,'native catalog offers '+name);
        await click(selector);await key('Home','Home',36);
        for(let n=0;n<presses;++n)await key('ArrowDown','ArrowDown',40);
        await key('Tab','Tab',9);
    };
    const label=selector=>evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});return s?s.value:null;})()`);
    const statusText=selector=>evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(selector)});return s?s.textContent:null;})()`);
    const statusFor=track=>statusText(`#loop-${track} .native-full-preset-status`);
    const labelFor=track=>label(select(track));
    // Test-only instrumentation: records real native invokes. No reply/state is forged.
    const instrument=()=>evaluate(`(()=>{const b=window.__JUCE__.backend;if(!window.__originalEmit)b.__originalEmit=b.emitEvent;
        window.__invokeLog=[];b.emitEvent=function(name,message){
            if(name==='__juce__invoke'){const r=message?.params?.[0];
                if(r?.operation==='fullPreset')window.__invokeLog.push({op:'fullPreset',track:r.track,name:r.name,resultId:message.resultId});
                else if(r?.operation==='signalChain')window.__invokeLog.push({op:'signalChain',track:r.track,order:r.order,resultId:message.resultId});
                else if(r?.operation==='loop')window.__invokeLog.push({op:'loop',track:r.track,action:r.action,resultId:message.resultId});}
            return b.__originalEmit.call(b,name,message);};})()`);
    // Hold exactly the next UI poll snapshot invoke. The native handles it when
    // released, so its first observation can be after a later native edit.
    const holdSnapshot=()=>evaluate(`(()=>{const b=window.__JUCE__.backend,old=b.emitEvent;window.__snapshotRelease=null;
        b.emitEvent=function(name,message){const r=message?.params?.[0];
            if(name==='__juce__invoke'&&r?.operation==='snapshot'&&r.knownGeneration!==undefined&&!window.__snapshotRelease){
                window.__snapshotRelease=()=>{b.emitEvent=old;old.call(b,name,message);};return;}
            return old.call(b,name,message);};})()`);
    const holdChain=()=>evaluate(`(()=>{const b=window.__JUCE__.backend,old=b.emitEvent;window.__chainRelease=null;
        b.emitEvent=function(name,message){const r=message?.params?.[0];
            if(name==='__juce__invoke'&&r?.operation==='signalChain'&&r.action==='set'&&!window.__chainRelease){
                window.__chainRelease=()=>{b.emitEvent=old;old.call(b,name,message);};return;}
            return old.call(b,name,message);};})()`);
    // Hold the bridge completion of the next fullPreset apply. The native request
    // is processed normally; only the page promise is delayed.
    const holdReply=(autoReleaseMs=4000)=>evaluate(`(()=>{const b=window.__JUCE__.backend;
        if(!window.__originalEmitByBackend)window.__originalEmitByBackend=b.emitByBackend;
        const oldEmit=b.emitEvent;window.__heldPresetId=null;window.__heldPresetRelease=null;
        b.emitEvent=function(name,message){const r=message?.params?.[0];
            if(name==='__juce__invoke'&&r?.operation==='fullPreset'&&r.action==='apply')window.__heldPresetId=message.resultId;
            return oldEmit.call(b,name,message);};
        window.__replyEmitRestore=()=>{b.emitEvent=oldEmit;window.__heldPresetId=null;};
        if(!window.__replyHoldInstalled){window.__replyHoldInstalled=true;
            b.emitByBackend=function(eventId,object){
                if(eventId==='__juce__complete'&&window.__heldPresetId){
                    let parsed=null;try{parsed=JSON.parse(object);}catch{}
                    if(parsed&&parsed.promiseId===window.__heldPresetId){
                        let delivered=false;const deliver=()=>{if(delivered)return;delivered=true;window.__heldPresetRelease=null;window.__heldPresetId=null;window.__originalEmitByBackend.call(b,eventId,object);};
                        window.__heldPresetRelease=deliver;setTimeout(deliver,${autoReleaseMs});return;}
                }
                return window.__originalEmitByBackend.call(b,eventId,object);};}
    })()`);

    // Audit the REAL five-second bridge deadline, beyond the existing four-second
    // delivery seam. Audio/native requests and timers are unchanged. The optional
    // selector runs these cases alone; the default run includes them at the end.
    // The bridge can prove only that its own invoke was dispatched; its request id
    // is not the native admission id, so a lost reply stays honestly unconfirmed.
    // The page's ordered queue keeps the in-flight preset ahead of a later clear,
    // so the browser can cover the timeout-then-clear ordering; clear/reprepare
    // before an unknown admission is covered by the controller contract.
    const auditDiagnosticsUi=async()=>{
        const nativeDiag=action=>rpc({operation:'diagnostics',action});
        const initial=await nativeDiag('get');
        assert(initial.ok&&initial.diagnostics&&!initial.diagnostics.enabled&&initial.diagnostics.count===0,'native diagnostics disabled default');
        const initialUi=await evaluate(`({status:document.getElementById('debug-status')?.textContent||'',button:document.getElementById('debug-toggle-btn')?.textContent||'',log:(document.getElementById('debug-log')?.textContent||'').slice(0,200)})`);
        assert.equal(initialUi.status,'[OFF]','diagnostics UI initial OFF');
        await click('#debug-toggle-btn');
        let enabledDiag=false;
        for(let n=0;n<120&&!enabledDiag;++n){
            const r=await nativeDiag('status');
            if(r.ok&&r.diagnostics.enabled&&await evaluate(`document.getElementById('debug-status')?.textContent==='[ON]'`))enabledDiag=true;
            else await wait(50);
        }
        if(!enabledDiag){
            const info=await evaluate(`({status:document.getElementById('debug-status')?.textContent,btn:document.getElementById('debug-toggle-btn')?.textContent,disabled:document.getElementById('debug-toggle-btn')?.disabled,hasUi:!!window.AionDiagnosticsUi})`);
            assert.fail('diagnostics UI+native enable '+JSON.stringify({info,native:(await nativeDiag('status')),errors}));
        }
        const probe='C:\\Users\\jorge\\private\\voice.wav';
        const rejected=await rpc({operation:'diagnosticsUiProbe',action:probe});
        assert.equal(rejected.ok,false,'diagnostics UI probe rejected');
        let captured=null;
        for(let n=0;n<80&&!captured;++n){
            const r=await nativeDiag('get');
            if(r.ok&&r.diagnostics.entries.some(e=>e.category==='error'&&e.text.includes('<path>')))captured=r;
            else await wait(50);
        }
        assert(captured,'native diagnostics captured redacted error');
        const nativeText=captured.diagnostics.text;
        assert(nativeText.includes('[error]')&&nativeText.includes('<path>'),'native diagnostics copy text includes redacted error');
        assert(!nativeText.includes('jorge')&&!nativeText.includes('voice.wav')&&!nativeText.includes('Users'),'native diagnostics copy text redacts private path');
        await untilDom(async()=>{const log=await evaluate(`document.getElementById('debug-log')?.textContent||''`);return log.includes('[native:error]')&&log.includes('<path>')&&!log.includes('jorge')&&!log.includes('voice.wav');},'diagnostics UI mirrors redacted native entries');
        await evaluate(`(()=>{window.__diagCopied=null;try{Object.defineProperty(navigator,'clipboard',{configurable:true,value:{writeText:async text=>{window.__diagCopied=String(text);}}});}catch(e){window.__diagClipboardOverride=String(e);}})()`);
        await click('#mod-debug [data-diag-action="copy"]');
        let copyState=null;
        for(let n=0;n<80&&!copyState;++n){
            const state=await evaluate(`({copied:typeof window.__diagCopied==='string'?window.__diagCopied:null,last:window.AionDiagnosticsUi&&window.AionDiagnosticsUi.lastCopyText?window.AionDiagnosticsUi.lastCopyText():''})`);
            if(state.last.includes('[native:error]')&&state.last.includes('<path>'))copyState=state;
            else await wait(50);
        }
        assert(copyState,'diagnostics COPY LOG produced copy text');
        assert(!copyState.last.includes('jorge')&&!copyState.last.includes('voice.wav')&&!copyState.last.includes('Users'),'diagnostics COPY LOG redacts private path');
        if(copyState.copied!==null){
            assert(copyState.copied.includes('[native:error]')&&copyState.copied.includes('<path>'),'diagnostics COPY LOG sent redacted text to clipboard');
            assert(!copyState.copied.includes('jorge')&&!copyState.copied.includes('voice.wav'),'clipboard copy contains no private path');
        }
        await wait(650);
        const mirrored=await evaluate(`(()=>{const log=document.getElementById('debug-log');const text=log?.textContent||'';const seqs=[...text.matchAll(/#(\\d+)/g)].map(m=>m[1]);return {text,seqs};})()`);
        assert(mirrored.seqs.length>0&&new Set(mirrored.seqs).size===mirrored.seqs.length,'diagnostics UI does not duplicate polled entries');
        // Collapsed Config DEBUG panel consumes the same accepted native stream.
        await untilDom(async()=>{
            const s=await evaluate(`(()=>{const d=document.getElementById('native-debug-section');return {exists:!!d,tag:d?.tagName,open:d?.open,summary:d?.querySelector('summary')?.textContent||'',host:d?.parentElement?.id||'',count:document.querySelectorAll('#native-debug-section').length,checked:document.getElementById('native-debug-verbose')?.checked};})()`);
            return s.exists&&s.tag==='DETAILS'&&s.open===false&&s.summary==='DEBUG'&&s.host==='native-config-extra'&&s.count===1&&s.checked===true;
        },'Config DEBUG panel collapsed at bottom of Config and mirrors shared enabled state');
        await evaluate(`(()=>{const d=document.getElementById('native-debug-section');d.open=true;d.dispatchEvent(new Event('toggle'));})()`);
        await untilDom(async()=>{
            const text=await evaluate(`document.getElementById('native-debug-report')?.textContent||''`);
            const events=await evaluate(`document.getElementById('native-debug-events')?.childElementCount||0`);
            return text.includes('AION LOCAL DIAGNOSTICS')&&text.includes('VERBOSE: ON')&&text.includes('LAST ERROR: #')&&events>0;
        },'Config DEBUG report built from shared native stream');
        const configReport=await evaluate(`document.getElementById('native-debug-report')?.textContent||''`);
        for(const line of ['DIAGNOSTICS STREAM: ON','ACTUAL SAMPLE RATE:','ENGINE SAMPLE RATE:','ACTUAL BUFFER:','REQUESTED SAMPLE RATE:','REQUESTED BUFFER:',
            'RUNTIME BACKEND:','DEVICE OPEN:','MASTER RECORDING:','EVENT HISTORY: ON'])
            assert(configReport.includes(line),'Config DEBUG report includes '+line);
        assert(configReport.includes('<path>')&&!configReport.includes('jorge')&&!configReport.includes('voice.wav')&&!configReport.includes('Users'),'Config DEBUG report shows redacted native error without private path');
        await evaluate(`(()=>{window.__configDiagCopied=null;try{Object.defineProperty(navigator,'clipboard',{configurable:true,value:{writeText:async text=>{window.__configDiagCopied=String(text);}}});}catch(e){window.__configDiagClipboardOverride=String(e);}})()`);
        await evaluate(`document.getElementById('native-debug-copy')?.click()`);
        await untilDom(async()=>{const st=await evaluate(`document.getElementById('native-debug-status')?.textContent||''`);return ['COPIED','COPIED (FALLBACK)','COPY FAILED - REPORT SHOWN BELOW'].includes(st);},'Config DEBUG copy report status');
        const configCopy=await evaluate(`({copied:typeof window.__configDiagCopied==='string'?window.__configDiagCopied:null,status:document.getElementById('native-debug-status')?.textContent||'',fallbackHidden:document.getElementById('native-debug-copy-fallback')?.hidden,fallbackValue:document.getElementById('native-debug-copy-fallback')?.value||''})`);
        const configCopyText=configCopy.copied??configCopy.fallbackValue;
        assert(configCopyText.includes('AION LOCAL DIAGNOSTICS')&&configCopyText.includes('LAST ERROR: #')&&configCopyText.includes('<path>'),'Config DEBUG copy report includes native error');
        assert(!configCopyText.includes('jorge')&&!configCopyText.includes('voice.wav')&&!configCopyText.includes('Users'),'Config DEBUG copy contains no private path');
        if(configCopy.copied!==null)assert.equal(configCopy.fallbackHidden,true,'successful Config copy keeps fallback hidden');
        await evaluate(`(()=>{try{Object.defineProperty(navigator,'clipboard',{configurable:true,value:{writeText:async()=>{throw new Error('SECRET_CLIPBOARD C:/private');}}});}catch(e){window.__configDiagClipboardOverride=String(e);}})()`);
        // The product's documented fallback calls document.execCommand('copy').
        // Stub it explicitly so WebView2's real clipboard command cannot make the
        // denied-clipboard branch depend on host clipboard state.
        await evaluate(`(()=>{
            window.__configDiagExecHadOwn=Object.prototype.hasOwnProperty.call(document,'execCommand');
            window.__configDiagExecOriginal=document.execCommand;
            window.__configDiagExecCalls=[];
            Object.defineProperty(document,'execCommand',{configurable:true,writable:true,value:cmd=>{window.__configDiagExecCalls.push(cmd);return true;}});
        })()`);
        await evaluate(`document.getElementById('native-debug-copy')?.click()`);
        await untilDom(async()=>{const st=await evaluate(`document.getElementById('native-debug-status')?.textContent||''`);return st==='COPIED (FALLBACK)';},'Config DEBUG clipboard fallback copy succeeds');
        const configFallbackCopy=await evaluate(`(()=>{const f=document.getElementById('native-debug-copy-fallback');return {calls:window.__configDiagExecCalls.slice(),hidden:f?.hidden,readOnly:f?.readOnly,value:f?.value||''};})()`);
        assert.deepEqual(configFallbackCopy.calls,['copy'],'Config fallback invokes document.execCommand copy once');
        assert.equal(configFallbackCopy.hidden,false,'Config fallback visible after clipboard denial and execCommand fallback');
        assert.equal(configFallbackCopy.readOnly,true,'Config fallback is read-only');
        assert(configFallbackCopy.value.includes('AION LOCAL DIAGNOSTICS')&&configFallbackCopy.value.includes('<path>')
            &&!configFallbackCopy.value.includes('SECRET')&&!configFallbackCopy.value.includes('jorge')&&!configFallbackCopy.value.includes('voice.wav'),'Config fallback exposes sanitized report only');
        await evaluate(`(()=>{Object.defineProperty(document,'execCommand',{configurable:true,writable:true,value:cmd=>{window.__configDiagExecCalls.push(cmd);return false;}});})()`);
        await evaluate(`document.getElementById('native-debug-copy')?.click()`);
        await untilDom(async()=>{const st=await evaluate(`document.getElementById('native-debug-status')?.textContent||''`);return st==='COPY FAILED - REPORT SHOWN BELOW';},'Config DEBUG clipboard failure fallback');
        const configFallback=await evaluate(`(()=>{const f=document.getElementById('native-debug-copy-fallback');return {calls:window.__configDiagExecCalls.slice(),hidden:f?.hidden,readOnly:f?.readOnly,value:f?.value||''};})()`);
        assert.deepEqual(configFallback.calls,['copy','copy'],'Config copy failure invokes document.execCommand copy after denial');
        assert.equal(configFallback.hidden,false,'Config fallback visible after clipboard denial');
        assert.equal(configFallback.readOnly,true,'Config fallback is read-only');
        assert(configFallback.value.includes('AION LOCAL DIAGNOSTICS')&&configFallback.value.includes('<path>')
            &&!configFallback.value.includes('SECRET')&&!configFallback.value.includes('jorge')&&!configFallback.value.includes('voice.wav'),'Config fallback exposes sanitized report only');
        await evaluate(`(()=>{if(window.__configDiagExecHadOwn)Object.defineProperty(document,'execCommand',{configurable:true,writable:true,value:window.__configDiagExecOriginal});else delete document.execCommand;delete window.__configDiagExecHadOwn;delete window.__configDiagExecOriginal;delete window.__configDiagExecCalls;})()`);
        // Real keyboard isolation in both DEBUG roots: Space inside DEBUG does not
        // reach document performance shortcuts; outside keys still do.
        const debugFocus=await evaluate(`(()=>{
            window.__debugKeySeen=[];
            window.__debugKeyListener=e=>window.__debugKeySeen.push({key:e.key,id:e.target?.id||e.target?.tagName});
            document.addEventListener('keydown',window.__debugKeyListener);
            const log=document.getElementById('debug-log');log.tabIndex=0;log.focus();
            return document.activeElement===log;
        })()`);
        assert(debugFocus,'legacy DEBUG log focus for real key isolation check');
        await key(' ','Space',32);
        assert.deepEqual(await evaluate(`window.__debugKeySeen.slice()`),[],'Space inside DEBUG root does not reach document shortcuts');
        await evaluate(`(()=>{document.body.tabIndex=-1;document.body.focus();})()`);
        await key('F1','F1',112);
        const outsideSeen=await evaluate(`window.__debugKeySeen.slice()`);
        assert(outsideSeen.some(e=>e.key==='F1'),'document keydown still receives real keys outside DEBUG');
        await evaluate(`(()=>{if(window.__debugKeyListener)document.removeEventListener('keydown',window.__debugKeyListener);})()`);
        await click('#mod-debug [data-diag-action="clear"]');
        await untilDom(async()=>{const r=await nativeDiag('status');return r.ok&&r.diagnostics.enabled&&r.diagnostics.count===0;},'diagnostics UI clear reaches native');
        await click('#debug-toggle-btn');
        await untilDom(async()=>{const r=await nativeDiag('status');return r.ok&&!r.diagnostics.enabled&&await evaluate(`document.getElementById('debug-status')?.textContent==='[OFF]'`);},'diagnostics UI disable');
        assert.equal(await evaluate(`document.getElementById('native-debug-verbose')?.checked`),false,'Config VERBOSE mirrors shared disabled state');
        const disabled=await nativeDiag('status');
        assert.equal(disabled.diagnostics.count,1,'disable retains its single disabled event');
    };

    const auditReplyTimeout=async(track,{clearAfterTimeout=false}={})=>{
        const callsBefore=await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===${track}).length`);
        await holdReply(20000);
        try{
            await choosePreset(select(track),'Voice (Lead)');
            const admission=await observeTransaction(track);
            const committed=await until(s=>s.fullPresetTerminal?.request===admission.request&&!s.fullPresetPending,
                'timeout audit exact native completion');
            assert.equal(committed.fullPresetTerminal.status,'ready');
            assert.equal(committed.fullPresetTerminal.audioReady,true);
            await untilDom(async()=>await evaluate('typeof window.__heldPresetRelease==="function"'),
                'timeout audit holds the real admission reply');
            const epoch=committed.tracks[track].clearEpoch;
            await wait(5500);
            const shown=await statusFor(track);
            console.log('AUDIT admission reply past bridge timeout:',JSON.stringify({block,track,clearAfterTimeout,
                request:admission.request,nativeStatus:committed.fullPresetTerminal.status,
                audioReady:committed.fullPresetTerminal.audioReady,shown}));
            assert(!shown.includes('not submitted'),
                'AUDIT FAILURE: a lost admission reply cannot certify that a proven audio commit was not submitted');
            assert(shown.includes('unconfirmed'),
                'the bridge transport id must not confirm or reject the lost native admission');
            assert.equal(await labelFor(track),'','an unknown outcome cannot borrow a factory label');
            assert.equal(await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===${track}).length`),callsBefore+1,
                'a transport timeout must not retry the preset');
            // The native commit is real and auto-named, but the selector has no exact
            // admission identity and must not relabel it.
            assert.equal((await snapshot()).tracks[track].name,'Voice (Lead)','the native auto-name is separate from the unconfirmed selector');
            assert.equal((await snapshot()).fullPresetTerminal.status,'ready','the native terminal exists but is not borrowed');
            if(clearAfterTimeout){
                // A real clear AFTER the timeout: the unconfirmed outcome must not
                // turn into a borrowed ready/cancelled label, and nothing is replayed.
                await click(`#loop-${track} .loop-track-delete`);
                await until(s=>s.tracks[track].clearEpoch!==epoch,'timeout audit clear after deadline');
                assert((await statusFor(track)).includes('unconfirmed'),'unknown delivery stays unconfirmed across a later clear');
                assert.equal(await labelFor(track),'','the later clear never creates a factory label');
                assert.equal((await snapshot()).tracks[track].name,'','the later clear clears the native name');
                assert.equal(await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===${track}).length`),callsBefore+1,
                    'the later clear never replays the request');
                await wait(300);
                assert((await statusFor(track)).includes('unconfirmed'),'no stale label/status mutates after the clear');
            }
        }finally{
            await evaluate('if(window.__heldPresetRelease)window.__heldPresetRelease()');
            await evaluate('window.__replyEmitRestore()');
        }
    };

    // The first CDP evaluate/snapshot can be dropped while WebView2 finishes its
    // initial navigation: the execution context is replaced, the old document's
    // pagehide rejects its in-flight requests and a reply for the old session is
    // ignored by the new document. Require a complete document whose execution
    // context (timeOrigin/href) is still the same across a real snapshot before
    // running any assertion; retry only this startup probe within a wall bound.
    const probeStart=Date.now();let stable=null;const probeNotes=[];
    while(!stable&&Date.now()-probeStart<60000){
        try{
            const view=await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(select(0))});return {native:typeof window.AionNative?.request==='function',select:!!s,ready:document.readyState,href:location.href,origin:performance.timeOrigin};})()`);
            if(view.native&&view.select&&view.ready==='complete'){
                const first=await snapshot();
                const confirm=await evaluate(`({href:location.href,origin:performance.timeOrigin})`);
                if(confirm.href===view.href&&confirm.origin===view.origin)stable={view,first};
            }
        }catch(error){probeNotes.push(String(error?.message??error));}
        if(!stable)await wait(100);
    }
    assert(stable,'startup probe did not reach a stable document: '+JSON.stringify(probeNotes.slice(-5)));
    console.log('STARTUP stable document:',JSON.stringify({href:stable.view.href,origin:stable.view.origin,audioReady:stable.first.audioReady,inputAvailable:stable.first.inputAvailable}));
    await until(s=>s.audioReady&&s.inputAvailable,'native ready');
    await evaluate(`document.documentElement.style.scrollBehavior='auto'`);
    await auditDiagnosticsUi();
    for(const [id,value]of [['masterGain',0],['inputMonitor',0],['syncMode',0],['autoPlayAfterRecord',0],['metronomeVolume',0]])assert((await rpc({operation:'setParameter',id,value})).ok);

    if(process.env.AION_FULL_PRESET_TIMEOUT_AUDIT==='1'){
        await instrument();
        await auditReplyTimeout(0);
        const recoveryBefore=(await snapshot()).fullPresetTerminal.request;
        const recoveryCalls=await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===0).length`);
        await choosePreset(select(0),'Ambient Pad');
        const recovered=await until(s=>s.fullPresetTerminal?.request>recoveryBefore&&!s.fullPresetPending&&s.fullPresetTerminal.status==='ready'&&s.tracks[0].signalChain==='KQBVDG','fresh explicit gesture after unknown timeout');
        assert.equal(recovered.fullPresetTerminal.settingsMatch,true);
        await untilDom(async()=>(await statusFor(0)).includes('ready')&&(await labelFor(0))==='Ambient Pad','fresh explicit gesture adopts its own label');
        assert.equal((await snapshot()).tracks[0].name,'Voice (Lead)','the native name policy preserves the existing loop name');
        assert.equal(await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===0).length`),recoveryCalls+1,'the fresh gesture sends exactly one new request');
        await auditReplyTimeout(19,{clearAfterTimeout:true});
        assert.equal(errors.length,0,JSON.stringify(errors));socket.close();return;
    }

    // ORIGINAL control + native 31-entry catalog, three Machine decisions disabled.
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(select(0))}).options.length`)!==32;++n)await wait(50);
    const catalog=await evaluate(`(()=>{const s=document.querySelector(${JSON.stringify(select(0))});return {count:s.options.length,placeholder:s.options[0].textContent,first:s.options[1].textContent,last:s.options[31].textContent,disabled:[...s.options].filter(o=>o.disabled).map(o=>({text:o.textContent,title:o.title}))};})()`);
    assert.equal(catalog.count,32);assert.equal(catalog.placeholder,'FULL PRESET');assert.equal(catalog.first,'[FULL] Init / Clean');assert.equal(catalog.last,'[FULL] Dub Echo');
    assert.equal(catalog.disabled.length,3,JSON.stringify(catalog.disabled));
    assert.deepEqual(catalog.disabled.map(o=>o.text.replace(' — unavailable','')),['[FULL] Guitar (Noise)','[FULL] Ambient Wash','[FULL] Drone (Deep Space)']);
    assert(catalog.disabled.every(o=>o.title.includes('Machine')),JSON.stringify(catalog.disabled));
    assert.equal((await evaluate(`[...document.querySelectorAll('#loop-0 select')].filter(s=>s.options[0]?.textContent==='FULL PRESET').length`)),1,'reuse the original FULL PRESET control');

    // Normal ordered apply: exact ready terminal, native label/settings refresh.
    await choosePreset(select(0),'Voice (Lead)');
    const admitted=await observeTransaction(0);
    const firstRequest=admitted.request;
    const ready=await until(s=>!s.fullPresetPending&&s.fullPresetTerminal?.request===firstRequest,'first exact terminal');
    assert.equal(ready.fullPresetTerminal.status,'ready');assert(ready.fullPresetTerminal.accepted&&ready.fullPresetTerminal.audioReady);
    assert.equal(ready.fullPresetTerminal.settingsMatch,true,'native proves current settings equal the adopted candidate');
    assert.equal(ready.fullPresetTerminal.target,0);assert.equal(ready.fullPresetTerminal.generation,ready.fullPresetGeneration);
    await untilDom(async()=>(await statusFor(0)).includes('ready'),'ready status reaches the selector');
    assert.equal(await labelFor(0),'Voice (Lead)');
    assert.equal((await snapshot()).tracks[0].name,'Voice (Lead)','the empty target received the factory auto name');
    assert.equal(await evaluate(`document.querySelector('#loop-0 [aria-label="Loop FX Chain"]').value`),'CQBATFODVKZG');
    const settings=await snapshot();
    assert(settings.tracks[0].equalizer.enabled&&Math.abs(settings.tracks[0].equalizer.values.p1Freq-1200)<1e-9);
    assert(settings.tracks[0].compressor.enabled&&Math.abs(settings.tracks[0].compressor.values.threshold+18)<1e-9);
    assert(settings.tracks[0].reverb.enabled&&Math.abs(settings.tracks[0].reverb.values.mix-0.22)<1e-9);
    for(const id of ['#loop-0-eq','#loop-0-compressor','#loop-0-reverb'])assert(await evaluate(`document.querySelector(${JSON.stringify(id)}).checked`),'effect toggle refreshed: '+id);

    // Manual edit invalidates the factory label and the native match fact.
    await enter('#loop-0 [aria-label="Loop FX Chain"]','Q');
    await until(s=>s.tracks[0].signalChain==='Q','manual chain after preset');
    await untilDom(async()=>(await labelFor(0))==='','manual edit clears the factory label');
    await untilDom(async()=>(await statusFor(0))==='','the old ready status is cleared beside changed settings');
    const manual=await snapshot();
    assert.equal(manual.fullPresetTerminal.status,'ready','historical terminal keeps its ready status');
    assert.equal(manual.fullPresetTerminal.audioReady,true,'historical terminal keeps its audio fact');
    assert.equal(manual.fullPresetTerminal.settingsMatch,false,'native invalidates the current-settings match');

    await evaluate('window.presetOld=true');await call('Page.reload');
    for(let n=0;n<120;++n){if(await evaluate(`!window.presetOld&&typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(select(0))})`))break;await wait(100);}
    await until(s=>s.audioReady,'ready after reload');
    const reloadedDiagnostics=await rpc({operation:'diagnostics',action:'get'});
    assert(reloadedDiagnostics.ok&&!reloadedDiagnostics.diagnostics.enabled&&reloadedDiagnostics.diagnostics.count===1,'diagnostics stays disabled across reload');
    assert.equal(await evaluate(`document.getElementById('debug-status')?.textContent||''`),'[OFF]','diagnostics UI stays OFF after reload');
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(select(0))}).options.length`)!==32;++n)await wait(50);
    assert.equal(await labelFor(0),'','reopened editor shows unselected, not a stale factory name');
    const reopened=await snapshot();assert.equal(reopened.tracks[0].signalChain,'Q');assert(Math.abs(reopened.tracks[0].equalizer.values.p1Freq-1200)<1e-9,'settings survive reload');

    // Custom UTF-8 name + second target.
    await enter('#loop-19 .track-name','Mine Ñandú');
    await until(s=>s.tracks[19].name==='Mine Ñandú','custom UTF-8 name');
    await choosePreset(select(19),'Ambient Pad');
    const second=await until(s=>s.fullPresetTerminal?.target===19&&!s.fullPresetPending&&s.tracks[19].signalChain==='KQBVDG','second target ready');
    assert.equal(second.fullPresetTerminal.status,'ready');
    await untilDom(async()=>(await labelFor(19))==='Ambient Pad','second target adopts its label');
    assert.equal((await snapshot()).tracks[19].name,'Mine Ñandú','custom UTF-8 name preserved');
    assert.equal((await snapshot()).midi.eqTrack,19,'the original selector click routes FX selection to its own target');

    await instrument();
    // Delayed first observation: hold the next UI poll snapshot, apply a preset,
    // then change the chain natively before releasing that snapshot. The native
    // handling of the released snapshot already contains the newer settings, so
    // the UI's first terminal observation must not certify them as the preset.
    await holdSnapshot();
    await untilDom(async()=>await evaluate('typeof window.__snapshotRelease==="function"'),'the UI poll snapshot is held');
    await choosePreset(select(2),'Voice (Lead)');
    const p1Admission=await observeTransaction(2);
    const p1Request=p1Admission.request;
    const p1Ready=await until(s=>s.fullPresetTerminal?.request===p1Request&&!s.fullPresetPending,'delayed-label commit');
    assert.equal(p1Ready.fullPresetTerminal.settingsMatch,true);
    const p1gen=(await snapshot()).generation;
    const chainReply=await rpc({operation:'signalChain',action:'set',track:2,order:'Q',generation:p1gen,expiresAt:Date.now()+3000});
    assert(chainReply.ok,'real manual chain edit accepted while the UI poll is held');
    await until(s=>s.tracks[2].signalChain==='Q'&&s.fullPresetTerminal.settingsMatch===false,'manual edit invalidates the native match');
    await evaluate('window.__snapshotRelease()');
    await untilDom(async()=>(await labelFor(2))==='','first-observed terminal after the edit has no factory label');
    assert.equal(await statusFor(2),'','the historical ready status is not shown beside changed settings');
    const p1After=await snapshot();
    assert.equal(p1After.fullPresetTerminal.status,'ready');assert.equal(p1After.fullPresetTerminal.audioReady,true);
    assert.equal(p1After.tracks[2].signalChain,'Q');

    // Delayed admission reply: the native request commits while the bridge
    // completion is held. The UI must stay in its submitting state (no guessed id,
    // no permanent unconfirmed), refuse a second gesture, then confirm its own
    // terminal when the reply arrives.
    await holdReply();
    await choosePreset(select(3),'Ambient Pad');
    const p2Admission=await observeTransaction(3);
    const p2Request=p2Admission.request;
    await untilDom(async()=>(await statusFor(3)).includes('queued'),'submitting/queued is shown separately');
    assert.equal(await labelFor(3),'Ambient Pad','the requested name is displayed while submitting');
    const p2Ready=await until(s=>s.fullPresetTerminal?.request===p2Request&&!s.fullPresetPending,'delayed-reply commit');
    assert.equal(p2Ready.fullPresetTerminal.status,'ready');
    assert((await statusFor(3)).includes('queued'),'the held reply has not installed an id yet');
    await choosePreset(select(3),'Voice (Lead)');
    const p2Calls=await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===3).length`);
    assert.equal(p2Calls,1,'a second gesture while submitting sends no second request');
    await evaluate('window.__heldPresetRelease()');
    await evaluate('window.__replyEmitRestore()');
    await untilDom(async()=>(await statusFor(3)).includes('ready'),'the exact reply confirms its own terminal');
    await untilDom(async()=>(await labelFor(3))==='Ambient Pad','the confirmed delayed reply adopts its label');
    assert((await snapshot()).tracks[3].name,'Ambient Pad','delayed reply still committed the factory auto name');

    // Ordered queue: a held older chain edit is ahead of the newer preset. The
    // preset cannot overtake it; after release the chain runs first and the newer
    // preset is the final authority.
    await holdChain();
    await enter('#loop-4 [aria-label="Loop FX Chain"]','Q');
    await untilDom(async()=>await evaluate('typeof window.__chainRelease==="function"'),'the older chain invoke is held');
    await choosePreset(select(4),'Voice (Lead)');
    assert(!(await evaluate(`window.__invokeLog.some(c=>c.op==='fullPreset'&&c.track===4)`)),'the newer preset waits behind the held older edit');
    await evaluate('window.__chainRelease()');
    const ordered=await until(s=>s.fullPresetTerminal?.target===4&&!s.fullPresetPending&&s.tracks[4].signalChain==='CQBATFODVKZG','ordered preset after older edit');
    assert.equal(ordered.fullPresetTerminal.status,'ready');
    const order=await evaluate(`window.__invokeLog.filter(c=>c.track===4&&(c.op==='signalChain'||c.op==='fullPreset')).map(c=>c.op)`);
    assert.deepEqual(order,['signalChain','fullPreset'],'the older edit ran first; the preset did not overtake it');
    assert.equal((await snapshot()).tracks[4].signalChain,'CQBATFODVKZG','the newer preset is final, not the older chain edit');
    await untilDom(async()=>(await labelFor(4))==='Voice (Lead)','ordered preset label');

    // A proven commit followed by a real target DEL (targets 0 and 19): the
    // historical ready/audio fact must survive while the current factory label and
    // current ready status are cleared by the lifecycle change, and no stale name
    // or preset replay is produced. A held-first-observation variant cannot carry
    // the DEL through the page's ordered queue, because that queue intentionally
    // requires a fresh audio snapshot before it dispatches ordinary commands; the
    // delayed-first-observation ordering itself is covered deterministically by the
    // unchanged-JS controller regression and the native historical-fact case.
    for(const target of [0,19]){
        // The invoke instrument above is single-install (its guard protects the
        // captured original); reuse its log and compare per-target deltas.
        const presetCalls=()=>evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===${target}).length`);
        const callsBefore=await presetCalls();
        await choosePreset(select(target),'Voice (Lead)');
        const admission=await observeTransaction(target);
        const request=admission.request;
        const committed=await until(s=>s.fullPresetTerminal?.request===request&&!s.fullPresetPending,'proven preset commit');
        assert.equal(committed.fullPresetTerminal.status,'ready');
        assert.equal(committed.fullPresetTerminal.audioReady,true);
        const epochBefore=committed.tracks[target].clearEpoch;
        await untilDom(async()=>(await labelFor(target))==='Voice (Lead)','the committed preset is labelled first');
        await click(`#loop-${target} .loop-track-delete`);
        await until(s=>s.tracks[target].clearEpoch!==epochBefore,'DEL reached audio after the proven commit');
        await untilDom(async()=>(await labelFor(target))==='','the real DEL invalidates the factory label');
        await untilDom(async()=>(await statusFor(target)).includes('ready')&&(await statusFor(target)).includes('cleared'),
            'the historical commit is shown separately from the cleared target');
        assert.equal((await snapshot()).tracks[target].name,'','the cleared target keeps no stale factory name');
        const after=await snapshot();
        assert.equal(after.fullPresetTerminal.status,'ready','the native historical terminal keeps ready');
        assert.equal(after.fullPresetTerminal.audioReady,true,'the native historical terminal keeps audioReady');
        assert.equal(after.fullPresetTerminal.settingsMatch,false,'the cleared settings no longer match the candidate');
        assert.equal(await presetCalls(),callsBefore+1,'no preset replay after the clear');
        await wait(300);
        assert.equal((await snapshot()).tracks[target].clearEpoch,epochBefore+1,'the DEL was not replayed or mutated later');
    }

    // DEL queue priority: a queued (never sent) preset is retired by DEL while the
    // older chain edit is still held; the clear then runs and no preset request
    // appears.
    await holdChain();
    await enter('#loop-5 [aria-label="Loop FX Chain"]','Q');
    await untilDom(async()=>await evaluate('typeof window.__chainRelease==="function"'),'DEL case chain invoke held');
    await choosePreset(select(5),'Voice (Lead)');
    assert(!(await evaluate(`window.__invokeLog.some(c=>c.op==='fullPreset'&&c.track===5)`)),'the queued preset has not been sent');
    const delEpoch=(await snapshot()).tracks[5].clearEpoch;
    await click('#loop-5 .loop-track-delete');
    await untilDom(async()=>(await statusFor(5)).includes('cancelled'),'DEL retires the queued preset');
    await evaluate('window.__chainRelease()');
    await until(s=>s.tracks[5].clearEpoch!==delEpoch,'DEL reached audio after the older edit');
    assert(!(await evaluate(`window.__invokeLog.some(c=>c.op==='fullPreset'&&c.track===5)`)),'no preset request was sent after DEL');
    assert.equal((await snapshot()).tracks[5].name,'','DEL cleared the target name');
    assert.equal(await labelFor(5),'');

    // STOP queue priority: a queued preset is retired by STOP ALL and its custom
    // name survives; no preset request appears.
    await enter('#loop-6 .track-name','Mine Stop');
    await until(s=>s.tracks[6].name==='Mine Stop','stop-case custom name');
    await holdChain();
    await enter('#loop-6 [aria-label="Loop FX Chain"]','Q');
    await untilDom(async()=>await evaluate('typeof window.__chainRelease==="function"'),'STOP case chain invoke held');
    await choosePreset(select(6),'Ambient Pad');
    assert(!(await evaluate(`window.__invokeLog.some(c=>c.op==='fullPreset'&&c.track===6)`)),'the STOP-queued preset has not been sent');
    await click('#native-stop-all');
    await untilDom(async()=>(await statusFor(6)).includes('cancelled'),'STOP retires the queued preset');
    await evaluate('window.__chainRelease()');
    await wait(400);
    assert(!(await evaluate(`window.__invokeLog.some(c=>c.op==='fullPreset'&&c.track===6)`)),'no preset request was sent after STOP');
    assert.equal((await snapshot()).tracks[6].name,'Mine Stop','STOP preserves the custom UTF-8 name');
    assert.equal(await labelFor(6),'');

    // Isolate the deadline audit from earlier per-track presentation state with a
    // real editor reload. This also proves the required status on a fresh model;
    // it is navigation, not a fake snapshot or a product timer change.
    await evaluate('window.presetOld=true');await call('Page.reload');
    for(let n=0;n<120;++n){if(await evaluate(`!window.presetOld&&typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(select(0))})`))break;await wait(100);}
    await until(s=>s.audioReady,'ready before the timeout audit');
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(select(0))}).options.length`)!==32;++n)await wait(50);
    await instrument();
    await auditReplyTimeout(0);
    // A fresh explicit selection after unknown delivery must not be stranded.
    const recoveryBefore=(await snapshot()).fullPresetTerminal.request;
    const recoveryCalls=await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===0).length`);
    await choosePreset(select(0),'Ambient Pad');
    const recovered=await until(s=>s.fullPresetTerminal?.request>recoveryBefore&&!s.fullPresetPending&&s.fullPresetTerminal.status==='ready'&&s.tracks[0].signalChain==='KQBVDG','fresh explicit gesture after unknown timeout');
    assert.equal(recovered.fullPresetTerminal.settingsMatch,true);
    await untilDom(async()=>(await statusFor(0)).includes('ready')&&(await labelFor(0))==='Ambient Pad','fresh explicit gesture adopts its own label');
    assert.equal((await snapshot()).tracks[0].name,'Voice (Lead)','the native name policy preserves the existing loop name');
    assert.equal(await evaluate(`window.__invokeLog.filter(c=>c.op==='fullPreset'&&c.track===0).length`),recoveryCalls+1,'the fresh gesture sends exactly one new request');
    await auditReplyTimeout(19,{clearAfterTimeout:true});
    // ---------------------------------------------------------------
    // External Python CLI and the SAME rendered editor: the test host owns a
    // LocalCommandServer on an isolated root, so tools/aion.py drives this exact
    // processor. CLI apply/get and the DOM must converge; a command the editor
    // did not issue must not borrow a factory label.
    const cliFile=path.join(repo,'build/windows/Release',`wav-export-${block}`,'cli-endpoint.json');
    let cliEndpoint;
    for(let n=0;n<100&&!cliEndpoint;++n){try{cliEndpoint=JSON.parse(fs.readFileSync(cliFile,'utf8'));}catch{}if(!cliEndpoint)await wait(100);}
    assert(cliEndpoint&&cliEndpoint.root&&cliEndpoint.instance,'the test host published its owned CLI endpoint');
    const {execFileSync}=require('node:child_process');
    const python=process.env.AION_CLI_PYTHON||process.env.PYTHON;
    assert(python,'AION_CLI_PYTHON is required for the external CLI convergence case');
    const cli=(...args)=>JSON.parse(execFileSync(python,[path.join(repo,'tools/aion.py'),'--root',cliEndpoint.root,'--instance',cliEndpoint.instance,...args],{encoding:'utf8',timeout:30000}));
    const cliKeys=['signalChain','equalizer','compressor','drives','delay','reverb','dusk','zigZ','griz','arp'];
    // The CLI mailbox serializes with 17 significant digits while the WebView
    // bridge uses its shorter form, so the same stored float can parse one ULP
    // apart. Compare the exact structure with a float-precision tolerance.
    const closeEnough=(a,b)=>{
        if(typeof a==='number'&&typeof b==='number')return Math.abs(a-b)<=1e-9*Math.max(1,Math.abs(a),Math.abs(b));
        if(Array.isArray(a)&&Array.isArray(b))return a.length===b.length&&a.every((v,i)=>closeEnough(v,b[i]));
        if(a&&b&&typeof a==='object'&&typeof b==='object'){
            const ka=Object.keys(a),kb=Object.keys(b);
            return ka.length===kb.length&&ka.every(k=>closeEnough(a[k],b[k]));}
        return a===b;};
    const sameCli=(getReply,snap,index)=>{for(const key of cliKeys)assert(closeEnough(getReply.settings[key],snap.tracks[index][key]),'CLI get '+key+' matches the rendered snapshot');};
    await evaluate('window.presetOld=true');await call('Page.reload');
    for(let n=0;n<120;++n){if(await evaluate(`!window.presetOld&&typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(select(0))})`))break;await wait(100);}
    await until(s=>s.audioReady,'ready before external CLI convergence');
    for(let n=0;n<80&&await evaluate(`document.querySelector(${JSON.stringify(select(0))}).options.length`)!==32;++n)await wait(50);
    // CLI apply target 0: exact native identity, shared settings, DOM refresh.
    const applied0=cli('fullpreset','1','apply','--name','Voice (Lead)');
    assert.equal(applied0.applied,true,JSON.stringify(applied0));
    assert.equal(applied0.status,'ready');
    const cliNative0=await until(s=>s.fullPresetTerminal?.request===applied0.requestId&&!s.fullPresetPending&&s.tracks[0].signalChain==='CQBATFODVKZG',
        'the external CLI apply reached this processor');
    assert.equal(cliNative0.fullPresetTerminal.target,0);
    assert.equal(cliNative0.fullPresetTerminal.status,'ready');
    assert.equal(cliNative0.fullPresetTerminal.audioReady,true);
    const got0=cli('fullpreset','1','get');
    assert.equal(got0.track,0);
    assert.equal(got0.generation,cliNative0.generation,'CLI get and the rendered snapshot share the audio generation');
    assert.equal(got0.fullPreset.outcome.request,applied0.requestId,'CLI get retains this exact request');
    assert.equal(got0.fullPreset.outcome.target,0);
    assert.equal(got0.fullPreset.outcome.status,'ready');
    assert.equal(got0.fullPreset.outcome.accepted,true);
    assert.equal(got0.fullPreset.outcome.audioReady,true);
    assert.equal(got0.fullPreset.outcome.settingsMatch,true);
    assert.equal(got0.fullPreset.outcome.lifecycle,'current');
    assert.equal(got0.settings.signalChain,'CQBATFODVKZG');
    sameCli(got0,cliNative0,0);
    await untilDom(async()=>await evaluate(`document.querySelector('#loop-0 [aria-label="Loop FX Chain"]').value`)==='CQBATFODVKZG',
        'the external CLI apply refreshed the real loop chain control');
    await untilDom(async()=>await evaluate(`document.querySelector('#loop-0 .track-name').value`)===cliNative0.tracks[0].name,
        'the external CLI apply refreshed the real loop name');
    for(const id of ['#loop-0-eq','#loop-0-compressor','#loop-0-reverb'])assert(await evaluate(`document.querySelector(${JSON.stringify(id)}).checked`),'CLI apply refreshed the real effect toggle '+id);
    assert.equal(await labelFor(0),'','the editor cannot prove a factory label for a command it did not issue');
    // Selected native FX panel shows the same stored values through a real click.
    const loopOneVia=await clickLoopOne();
    try{
        await untilDom(async()=>((await evaluate(`document.getElementById('native-eq-title')?.textContent||''`)).includes('Loop 1')),
            'the native FX panel selected Loop 1 via '+loopOneVia);
    }catch(error){throw Error(error.message+' '+JSON.stringify(await fxDiagnostics()));}
    const fxDom=await evaluate(`(()=>{const title=document.getElementById('native-eq-title'),slider=document.getElementById('eqP1Freq'),enabled=document.getElementById('native-eq-enabled');return {title:title?title.textContent:'',slider:slider?Number(slider.value):null,enabled:enabled?!!enabled.checked:null};})()`);
    assert(fxDom.title.includes('Loop 1'),JSON.stringify(fxDom));
    assert(Math.abs(fxDom.slider-1200)<1e-9,'the selected EQ panel shows the stored p1Freq: '+JSON.stringify(fxDom));
    assert.equal(fxDom.enabled,true);
    console.log('AUDIT CLI apply/get and real DOM convergence:',JSON.stringify({block,track:0,request:applied0.requestId,
        title:fxDom.title,eqP1Freq:fxDom.slider,via:loopOneVia}));
    // Real pointer/key manual edit, then CLI get must report it truthfully.
    await enter('#loop-0 [aria-label="Loop FX Chain"]','Q');
    await until(s=>s.tracks[0].signalChain==='Q'&&s.fullPresetTerminal?.settingsMatch===false,'manual edit after the CLI apply');
    const gotEdited=cli('fullpreset','1','get');
    assert.equal(gotEdited.settings.signalChain,'Q');
    assert.equal(gotEdited.fullPreset.outcome.request,applied0.requestId);
    assert.equal(gotEdited.fullPreset.outcome.status,'ready');
    assert.equal(gotEdited.fullPreset.outcome.audioReady,true);
    assert.equal(gotEdited.fullPreset.outcome.settingsMatch,false);
    assert.equal(gotEdited.fullPreset.outcome.lifecycle,'modified');
    // GUI selection on target 19, then external CLI get and a CLI chain edit.
    await choosePreset(select(19),'Ambient Pad');
    const admitted19=await observeTransaction(19);
    const ready19=await until(s=>s.fullPresetTerminal?.request===admitted19.request&&!s.fullPresetPending&&s.tracks[19].signalChain==='KQBVDG',
        'the GUI selection committed on this processor');
    assert.equal(ready19.fullPresetTerminal.status,'ready');
    await untilDom(async()=>(await labelFor(19))==='Ambient Pad','the GUI selection adopts its own factory label');
    const guiGet=cli('fullpreset','20','get');
    assert.equal(guiGet.fullPreset.outcome.request,admitted19.request,'CLI get sees the GUI-issued request');
    assert.equal(guiGet.fullPreset.outcome.target,19);
    assert.equal(guiGet.fullPreset.outcome.status,'ready');
    assert.equal(guiGet.fullPreset.outcome.settingsMatch,true);
    assert.equal(guiGet.fullPreset.outcome.lifecycle,'current');
    assert.equal(guiGet.settings.signalChain,'KQBVDG');
    assert.equal(guiGet.name,ready19.tracks[19].name);
    sameCli(guiGet,ready19,19);
    const chain19=cli('chain','20','set','Q');
    assert.equal(chain19.applied,true,JSON.stringify(chain19));
    await until(s=>s.tracks[19].signalChain==='Q'&&s.fullPresetTerminal?.settingsMatch===false,'external CLI manual edit after the GUI commit');
    await untilDom(async()=>await evaluate(`document.querySelector('#loop-19 [aria-label="Loop FX Chain"]').value`)==='Q',
        'the external CLI edit refreshed the real DOM chain');
    const afterManual=cli('fullpreset','20','get');
    assert.equal(afterManual.settings.signalChain,'Q');
    assert.equal(afterManual.fullPreset.outcome.request,admitted19.request);
    assert.equal(afterManual.fullPreset.outcome.audioReady,true);
    assert.equal(afterManual.fullPreset.outcome.settingsMatch,false);
    assert.equal(afterManual.fullPreset.outcome.lifecycle,'modified');
    await untilDom(async()=>(await labelFor(19))==='','the external CLI edit invalidates the earlier GUI label');
    // Reload keeps the CLI-owned settings, and a real pointer DEL is reflected by get.
    await evaluate('window.presetOld=true');await call('Page.reload');
    for(let n=0;n<120;++n){if(await evaluate(`!window.presetOld&&typeof window.AionNative?.request==='function'&&!!document.querySelector(${JSON.stringify(select(19))})`))break;await wait(100);}
    await until(s=>s.audioReady,'ready before the CLI reload/DEL case');
    await untilDom(async()=>await evaluate(`document.querySelector('#loop-19 [aria-label="Loop FX Chain"]').value`)==='Q',
        'the reloaded editor keeps the CLI-owned manual chain');
    const beforeDel=cli('fullpreset','20','get');
    assert.equal(beforeDel.settings.signalChain,'Q');
    assert.equal(beforeDel.fullPreset.outcome.request,admitted19.request);
    const epoch19=(await snapshot()).tracks[19].clearEpoch;
    await click('#loop-19 .loop-track-delete');
    await until(s=>s.tracks[19].clearEpoch!==epoch19,'the real pointer DEL reached audio');
    const afterDel=cli('fullpreset','20','get');
    assert.equal(afterDel.settings.signalChain,'QCATFODBVKZG');
    assert.equal(afterDel.name,'');
    assert.equal(afterDel.fullPreset.outcome.request,admitted19.request);
    assert.equal(afterDel.fullPreset.outcome.status,'ready');
    assert.equal(afterDel.fullPreset.outcome.audioReady,true);
    assert.equal(afterDel.fullPreset.outcome.settingsMatch,false);
    assert.equal(afterDel.fullPreset.outcome.lifecycle,'modified');
    console.log('AUDIT external CLI get after reload/DEL:',JSON.stringify({block,track:19,request:admitted19.request,
        chain:afterDel.settings.signalChain,status:afterDel.fullPreset.outcome.status,lifecycle:afterDel.fullPreset.outcome.lifecycle}));
    assert.equal(errors.length,0,JSON.stringify(errors));
    console.log(`PASS actual FULL PRESET UI ${block}: original selector/catalog, ordered admission/ready, native-settings label proof, delayed snapshot label, delayed reply, held-older-edit ordering, DEL/STOP queue priority, proven historical commit kept truthful across a real DEL (targets 0/19), lost-reply timeout stays unconfirmed without borrowing an identity at the actual 5000ms deadline including a real clear after it (targets 0/19), a fresh explicit selection still recovers and labels its own request, external Python CLI apply/get convergence with this same editor through an owned LocalCommandServer (targets 0/19 including a selected FX panel, real manual edit, reload and pointer DEL), custom names and zero exceptions`);
    socket.close();
})().catch(error=>{console.error(error);socket?.close();process.exitCode=1;});
