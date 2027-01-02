// SPDX-License-Identifier: AGPL-3.0-only
// Presentation only. Commands and response curves use the SAME native settings
// as CLI. No AudioContext, live filter access, analyser or second audio engine.
(() => {
    // Shared regular-effect catalog and panel provisioning. Loop track and
    // input-placement UI both provision the same regular panel factories with
    // explicit target adapters; no second effect catalog is cloned.
    const catalog=Object.freeze([
        {key:'eq',backend:'native:eq',letter:'Q',name:'EQ',panel:'AionEqualizerPanel',toggle:'eQ',color:'#4fd'},
        {key:'compressor',backend:'native:compressor',letter:'C',name:'Compressor',panel:'AionCompressorPanel',toggle:'Comp',color:'lightgreen'},
        {key:'arpDelay',backend:'native:arpDelay',letter:'A',name:'Arp Delay',panel:'AionArpPanel',toggle:'Arpd',color:'#e0f'},
        {key:'drive',backend:'native:drive',letter:'T',name:'Distortion',panel:'AionDrivePanel',toggle:'disTr',color:'yellow'},
        {key:'fuzz',backend:'native:fuzz',letter:'F',name:'Fuzz',panel:'AionDrivePanel',toggle:'Fuzz',color:'orange'},
        {key:'overdrive',backend:'native:overdrive',letter:'O',name:'Overdrive',panel:'AionDrivePanel',panelKey:'drive',toggle:'Odrv',color:'red'},
        {key:'delay',backend:'native:delay',letter:'D',name:'Delay',panel:'AionDelayPanel',toggle:'Dlay',color:'green'},
        {key:'reverb',backend:'native:reverb',letter:'B',name:'Reverb',panel:'AionReverbPanel',toggle:'revB',color:'lightblue'},
        {key:'dusk',backend:'native:dusk',letter:'K',name:'Dusk',panel:'AionDuskPanel',toggle:'dusK',color:'SlateBlue'},
        {key:'zigZ',backend:'native:zigZ',letter:'Z',name:'ZigZ',panel:'AionZigZPanel',toggle:'zigZ',color:'#ff00ff'},
        {key:'griz',backend:'native:griz',letter:'G',name:'Griz',panel:'AionGrizPanel',toggle:'Griz',color:'gray'}
    ]);
    window.AionEffectCatalog=catalog;
    // Shared regular-track metadata, catalog membership, chain lookup and the
    // revision-fenced drone/sampler command adapter. Definitions only: panels,
    // editable settings, intents, queues and optimistic replies stay isolated
    // per target kind and per track.
    const driveSlots=Object.freeze({T:0,O:1,F:2});
    const driveSchemas=Object.freeze({T:'distortion',O:'overdrive',F:'fuzz'});
    const reverbFields=Object.freeze(['volume','mix','duration','decay','damp','predelay']);
    const defaultChainOrder='QCATFODBVKZG';
    const knownChainCodes='BVDTFOCKQAZGH';
    const trackSupportedLetters='QCDTFBKZGO';
    const entryMeta=meta=>Object.freeze({...meta,
        panelKey:meta.panelKey||meta.key,
        schema:meta.schema||driveSchemas[meta.letter]||meta.key,
        driveIndex:driveSlots[meta.letter]});
    const overdrive=entryMeta(catalog.find(meta=>meta.letter==='O')||{
        key:'overdrive',backend:'native:overdrive',letter:'O',name:'Overdrive',
        panel:'AionDrivePanel',panelKey:'drive',toggle:'Odrv',color:'red'});
    const trackFx={
        defaultChainOrder,
        knownChainCodes,
        trackSupportedLetters,
        overdrive,
        driveIndex(meta){return driveSlots[typeof meta==='string'?meta:meta?.letter];},
        schemaName(meta){return meta?(driveSchemas[meta.letter]||meta.key):'';},
        index(supported,definitions=catalog){
            const allowed=String(supported??'');
            const result=new Map();
            for(const meta of definitions)
                if(allowed.includes(meta.letter))result.set(meta.letter,entryMeta(meta));
            if(allowed.includes('O')&&!result.has('O'))result.set('O',overdrive);
            return result;
        },
        ordered(order,index){
            return [...new Set(String(order??''))].filter(letter=>index.has(letter));
        },
        // Default chain derived from the shared regular loop order for the
        // supported metadata set (new/legacy-missing samplers).
        defaultOrder(index){
            return index&&typeof index.has==='function'
                ?[...defaultChainOrder].filter(letter=>index.has(letter)).join('')
                :defaultChainOrder;
        },
        orderedCatalog(definitions=catalog,order=defaultChainOrder){
            const text=String(order??'');
            return [...text].map(letter=>definitions.find(meta=>meta.letter===letter)).filter(Boolean)
                .concat(definitions.filter(meta=>!text.includes(meta.letter)));
        },
        orderPattern(definitions=catalog,max=16){
            return new RegExp('^['+definitions.map(meta=>meta.letter).join('')+']{0,'+max+'}$');
        },
        toggleMeta(meta){
            const canonical=catalog.find(entry=>entry.key===meta?.key)||(meta?.letter==='O'?overdrive:null);
            return {label:meta?.toggle||canonical?.toggle||String(meta?.letter||''),
                color:meta?.color||canonical?.color||'#888'};
        },
        entry(chain,meta){
            if(!chain||!meta)return null;
            const slot=driveSlots[meta.letter];
            return slot===undefined?chain[meta.key==='eq'?'equalizer':meta.key]
                :chain.drives?.[slot];
        },
        schema(meta,schemas=window.AionEffectUiSchemas){
            if(!meta)return null;
            if(meta.letter==='B'){
                const presets=window.AionReverbPresetNames;
                return Array.isArray(presets)?{names:reverbFields,presets}:null;
            }
            return schemas?.[driveSchemas[meta.letter]||meta.key]||null;
        },
        parameterIndex(schema,position,length){
            if(!schema||!Array.isArray(schema.names)||position<0||position>=schema.names.length)return -1;
            const index=Array.isArray(schema.indices)?schema.indices[position]:position;
            return Number.isInteger(index)&&index>=0&&index<length?index:-1;
        },
        state(meta,chain,enabledOverride){
            const entry=trackFx.entry(chain,meta),schema=trackFx.schema(meta);
            if(!entry||!schema||!Array.isArray(schema.names)||!Array.isArray(entry.values))return null;
            const values=Object.fromEntries(schema.names.map((name,position)=>{
                const index=trackFx.parameterIndex(schema,position,entry.values.length);
                return [name,index<0?0:Number(entry.values[index])];
            }));
            const enabled=enabledOverride===undefined?!!entry.enabled:!!enabledOverride;
            if(meta.letter==='B'){
                const presetIndex=Number(entry.preset??0);
                return {enabled,engine:'convolution',room:entry.room??'studio',
                    preset:presetIndex>0?(schema.presets[presetIndex-1]||''):'',values,plate:{}};
            }
            const presetIndex=Number(entry.preset??0);
            return {...entry,enabled,
                preset:Array.isArray(schema.presets)&&presetIndex>0?(schema.presets[presetIndex-1]||''):'',
                values};
        },
        chainPresetCatalog(snapshot,options={}){
            const index=options.index,plural=options.plural||'tracks';
            const entries=[],seen=new Set();
            const target=options.target;
            const curated=target&&snapshot?.presetCatalog?.chain?.[target];
            const source=Array.isArray(snapshot?.chainPresets)?snapshot.chainPresets:[];
            const canonical=order=>{
                const text=String(order??'').toUpperCase();
                if(!text||text.length>16)return false;
                for(const letter of text)if(!knownChainCodes.includes(letter))return false;
                return new Set(text).size===text.length;
            };
            const unsupportedOf=order=>[...new Set([...String(order??'').toUpperCase()].filter(letter=>
                knownChainCodes.includes(letter)&&!index.has(letter)))];
            if(Array.isArray(curated)){
                for(const preset of curated){
                    if(!preset||typeof preset.name!=='string'||!preset.name)continue;
                    const order=String(preset.order??'').toUpperCase();
                    const canonicalOrder=canonical(order),unsupported=unsupportedOf(order);
                    const reason=!canonicalOrder?'unsupported chain order'
                        :(unsupported.length?`unsupported effects ${unsupported.join('/')}`:'');
                    entries.push({kind:'factory',curated:true,value:'factory:'+preset.name,name:preset.name,order,group:String(preset.group??''),
                        label:'[CHAIN] '+preset.name,disabled:!!reason,
                        title:reason?`Unavailable on ${plural}: ${reason}`:`Chain order only: ${order}; keep current effect settings`});
                }
            }else{
            for(const preset of source){
                if(!preset||preset.kind==='user'||preset.id!=null)continue;
                const name=String(preset.name??''),order=String(preset.order??'').toUpperCase();
                if(!name)continue;
                const canonicalOrder=canonical(order),unsupported=unsupportedOf(order);
                const reason=!canonicalOrder?'unsupported chain order'
                    :(unsupported.length?`unsupported effects ${unsupported.join('/')}`:'');
                entries.push({kind:'factory',value:'factory:'+name,name,order,label:'[CHAIN] '+name,
                    disabled:!!reason,
                    title:reason?`Unavailable on ${plural}: ${reason}`:`Chain order only: ${order}; keep current effect settings`});
            }
            }
            const userSources=[];
            if(Array.isArray(snapshot?.mixer?.chainPresets))userSources.push(...snapshot.mixer.chainPresets);
            for(const preset of source)if(preset&&(preset.kind==='user'||(preset.kind!=='factory'&&preset.id!=null)))userSources.push(preset);
            for(const preset of userSources){
                if(!preset)continue;
                const presetId=Number(preset.id),name=String(preset.name??''),order=String(preset.order??'').toUpperCase();
                if(!name||!Number.isInteger(presetId)||presetId<1||presetId>0xfffffffe||seen.has(presetId))continue;
                seen.add(presetId);
                const canonicalOrder=canonical(order),unsupported=unsupportedOf(order);
                const reason=!canonicalOrder?'chain needs repeated or unsupported letters'
                    :(unsupported.length?`unsupported effects ${unsupported.join('/')}`:'');
                entries.push({kind:'user',value:'user:'+String(presetId),id:presetId,name,order,
                    label:'[CHAIN] '+name,disabled:!!reason,
                    title:reason?`Unavailable on ${plural}: ${reason}`:`User chain preset: order only, keep effect settings (${order})`});
            }
            return entries;
        },
        // Shared regular-track full-preset option builder for drone and
        // sampler targets. Only their verified native labels/fallback differ.
        fullPresetEntries(source,options={}){
            const unavailableSuffix=options.unavailableSuffix??' — unavailable';
            const availableTitle=options.availableTitle??'Load Complete Sampler FX Preset';
            const unavailableTitle=options.unavailableTitle??'Unavailable in this native build';
            const entries=[];
            for(const entry of Array.isArray(source)?source:[]){
                const name=String(entry?.name??'');
                if(!name)continue;
                const available=!!entry?.available;
                entries.push({value:name,group:String(entry?.group??''),
                    label:available?'[FULL] '+name:'[FULL] '+name+unavailableSuffix,
                    disabled:!available,
                    title:available?availableTitle:String(entry?.reason||unavailableTitle)});
            }
            return entries;
        },
        samplerFullPresetEntries(snapshot){
            const source=Array.isArray(snapshot?.samplerFullPresets)?snapshot.samplerFullPresets
                :(Array.isArray(snapshot?.fullPresets)?snapshot.fullPresets.map(entry=>({
                    name:entry?.name,available:false,reason:'Sampler full preset catalog unavailable'})):[]);
            return trackFx.fullPresetEntries(source);
        },
        syncOptions(select,entries,placeholder){
            const key=JSON.stringify(entries.map(entry=>[entry.value,entry.label,entry.title||'',!!entry.disabled,entry.group||'']));
            if(select.dataset.catalogKey===key)return false;
            select.dataset.catalogKey=key;
            const placeholderOption=document.createElement('option');
            placeholderOption.value='';placeholderOption.textContent=placeholder;
            select.replaceChildren(placeholderOption);
            const groups=new Map();
            for(const entry of entries){
                const option=document.createElement('option');
                option.value=entry.value;option.textContent=entry.label;
                option.title=entry.title||'';option.disabled=!!entry.disabled;
                if(entry.group){
                    let group=groups.get(entry.group);
                    if(!group){group=document.createElement('optgroup');group.label=entry.group;groups.set(entry.group,group);select.append(group);}
                    group.append(option);
                }else select.append(option);
            }
            return true;
        },
        createAdapter(options){
            const {kind,noun,plural,index}=options;
            const snapshot=options.snapshot,current=options.current,rpc=options.rpc,notify=options.notify,equalizer=options.equalizer;
            const inlineWidth=kind==='sampler';
            const fallbackOrder=kind==='sampler'?trackFx.defaultOrder(index):'';
            const effectFallback=kind==='sampler'?noun+' FX edit failed':noun+' effect edit failed';
            const scopes=new Map(),replies=new Map(),queues=new Map(),intents=new Map();
            let intentSerial=0;
            const generation=()=>snapshot()?.generation;
            const isAlive=()=>options.isAlive?!!options.isAlive():true;
            const chainKey=chain=>JSON.stringify(chain??null);
            const literalInfo=id=>{
                const model=current(id),chain=model?.chain??null;
                let revision;
                if(Number.isSafeInteger(model?.chainRevision))revision=model.chainRevision;
                else if(Number.isSafeInteger(chain?.revision))revision=chain.revision;
                return {model,chain,revision};
            };
            const withEnvelope=(payload,gen)=>{
                const request={operation:kind,...payload};
                if(kind==='sampler'){request.generation=gen;request.expiresAt=Date.now()+3000;}
                return request;
            };
            const intentMap=id=>{
                let map=intents.get(id);
                if(!map){map=new Map();intents.set(id,map);}
                return map;
            };
            const setIntent=(id,letter,value)=>{
                const map=intentMap(id);
                const intent={id,letter,value:!!value,generation:generation(),serial:++intentSerial};
                map.set(letter,intent);
                return intent;
            };
            const settleIntent=intent=>{
                if(!intent)return;
                const map=intents.get(intent.id);
                if(map?.get(intent.letter)===intent){
                    map.delete(intent.letter);
                    if(!map.size)intents.delete(intent.id);
                }
            };
            const dropIntents=id=>{intents.delete(id);};
            const view=id=>{
                const info=literalInfo(id);
                const literal={chain:info.chain,revision:info.revision,optimistic:false};
                const reply=replies.get(id);
                if(!reply)return literal;
                const gen=generation();
                if(reply.generation!==gen){replies.delete(id);dropIntents(id);return literal;}
                const snapKey=chainKey(info.chain),revision=info.revision;
                if(revision!==undefined){
                    if(revision>reply.revision){replies.delete(id);dropIntents(id);return literal;}
                    if(snapKey===reply.chainKey&&revision===reply.revision){
                        replies.delete(id);
                        return {chain:info.chain,revision,optimistic:false};
                    }
                    if(revision<reply.revision)
                        return {chain:reply.chain,revision:reply.revision,optimistic:true};
                    replies.delete(id);dropIntents(id);return literal;
                }
                if(snapKey===reply.chainKey){
                    replies.delete(id);
                    return {chain:info.chain,revision:reply.revision,optimistic:false};
                }
                if(snapKey===reply.baseKey||(reply.olderKeys&&reply.olderKeys.includes(snapKey)))
                    return {chain:reply.chain,revision:reply.revision,optimistic:true};
                replies.delete(id);dropIntents(id);return literal;
            };
            const cacheReply=(id,generationValue,reply)=>{
                if(!reply?.chain||!Number.isSafeInteger(reply.chainRevision))return;
                const info=literalInfo(id),snapKey=chainKey(info.chain),replyKey=chainKey(reply.chain);
                const prior=replies.get(id);
                let baseChain=info.chain,baseKey=snapKey,olderKeys=[];
                if(prior&&prior.generation===generationValue){
                    if(snapKey===prior.baseKey||snapKey===prior.chainKey||(prior.olderKeys&&prior.olderKeys.includes(snapKey))){
                        baseChain=prior.baseChain;baseKey=prior.baseKey;
                        olderKeys=[...(prior.olderKeys||[])];
                        if(prior.chainKey!==replyKey&&!olderKeys.includes(prior.chainKey))olderKeys.push(prior.chainKey);
                    }
                }
                if(olderKeys.length>32)olderKeys=olderKeys.slice(olderKeys.length-32);
                if(info.revision!==undefined&&info.revision>=reply.chainRevision&&snapKey===replyKey){
                    replies.delete(id);return;
                }
                replies.set(id,{generation:generationValue,chain:reply.chain,revision:reply.chainRevision,
                    baseChain,baseKey,chainKey:replyKey,olderKeys});
            };
            const applyIntents=(id,chain)=>{
                const map=intents.get(id);
                if(!map?.size||!chain)return chain;
                const gen=generation();
                let clone=null,drives=null,stale=false;
                const ensureClone=()=>{if(!clone)clone={...chain};return clone;};
                for(const [letter,intent] of [...map]){
                    if(intent.generation!==gen){map.delete(letter);stale=true;continue;}
                    if(letter==='R'){
                        if(!!chain.reverse!==intent.value){const copy=ensureClone();copy.reverse=intent.value;}
                        continue;
                    }
                    const meta=index.get(letter);if(!meta)continue;
                    const slot=driveSlots[letter];
                    if(slot!==undefined){
                        const holder=chain.drives?.[slot];
                        if(holder&&!!holder.enabled!==intent.value){
                            if(!drives)drives=[...(chain.drives||[])];
                            drives[slot]={...holder,enabled:intent.value};
                        }
                    }else{
                        const prop=meta.key==='eq'?'equalizer':meta.key;
                        const holder=chain[prop];
                        if(holder&&!!holder.enabled!==intent.value){
                            const copy=ensureClone();copy[prop]={...holder,enabled:intent.value};
                        }
                    }
                }
                if(stale&&!map.size)intents.delete(id);
                if(drives){const copy=ensureClone();copy.drives=drives;}
                return clone||chain;
            };
            const displayChain=id=>applyIntents(id,view(id).chain);
            const orderFor=(id,model,chainView=view(id))=>{
                if(chainView.optimistic&&typeof chainView.chain?.order==='string')return chainView.chain.order;
                const order=model?.signalChain??chainView.chain?.order??model?.chain?.order;
                return order==null?fallbackOrder:String(order);
            };
            const enqueue=(id,task,intent)=>{
                const gen=generation();
                const pending=(queues.get(id)||Promise.resolve()).then(async()=>{
                    if(!isAlive()||generation()!==gen)throw Error(`${noun} session changed; retry the edit`);
                    return task(gen);
                }).catch(error=>{
                    settleIntent(intent);
                    const message=String(error?.message??error);
                    if(typeof notify==='function')notify(message);
                    return {ok:false,error:message};
                });
                queues.set(id,pending);
                return pending;
            };
            const readCurrent=async(id,gen)=>{
                const expected=view(id).revision;
                const read=await rpc(withEnvelope({action:'chainGet',id},gen));
                if(!read?.ok||!Number.isSafeInteger(read.chainRevision)
                    ||(expected!==undefined&&read.chainRevision!==expected)){
                    if(expected!==undefined)replies.delete(id);
                    throw Error(read?.error||`${noun} FX changed; retry the edit`);
                }
                return read;
            };
            const request=(id,build,intent,fallback)=>{
                return enqueue(id,async gen=>{
                    const read=await readCurrent(id,gen);
                    const fields=typeof build==='function'?build(read.chain,read.chainRevision):build;
                    if(!fields)throw Error(`${noun} FX edit unavailable`);
                    if(!isAlive()||generation()!==gen)throw Error(`${noun} session changed; retry the edit`);
                    const reply=await rpc(withEnvelope({id,expectedRevision:read.chainRevision,...fields},gen));
                    if(!reply?.ok)throw Error(reply?.error||fallback||`${noun} FX edit failed`);
                    cacheReply(id,gen,reply);
                    settleIntent(intent);
                    return reply;
                },intent);
            };
            const effectRequest=(id,meta,action,data={},intent)=>{
                return enqueue(id,async gen=>{
                    const read=await readCurrent(id,gen),chain=read.chain;
                    const settings=trackFx.entry(chain,meta),schema=trackFx.schema(meta);
                    if(!settings)throw Error(`${noun} effect controls are not ready`);
                    const request={action:'chainSet',effect:meta.letter==='B'?'reverb':(meta.key==='eq'?'equalizer':meta.key)};
                    // Carry the per-target order from the same revision-fenced
                    // chain read. Shared checkboxes and regular panel edits then
                    // preserve default, custom and explicit-empty orders alike.
                    // Legacy v4 states can display a nonempty signalChain while
                    // the native Chain order is still empty; heal only that
                    // mismatch from the matching displayed revision, never from
                    // an optimistic/stale view or an explicit empty chain.
                    if(typeof chain?.order==='string')request.order=chain.order;
                    const chainView=view(id),model=current(id);
                    if(!request.order&&!chainView.optimistic
                        &&Number.isSafeInteger(chainView.revision)&&chainView.revision===read.chainRevision
                        &&typeof model?.signalChain==='string'&&model.signalChain){
                        const displayedOrder=orderFor(id,model,chainView);
                        if(typeof displayedOrder==='string'&&displayedOrder)request.order=displayedOrder;
                    }
                    const slot=driveSlots[meta.letter];
                    if(slot!==undefined){request.effect='drive';request.index=slot;}
                    const applyPatch=patch=>{
                        if(!schema||!Array.isArray(schema.names))throw Error(`${noun} effect controls are not ready`);
                        if(!Array.isArray(settings.values))throw Error(`Invalid ${kind} effect values`);
                        const values=[...settings.values];
                        for(const [key,value] of Object.entries(patch)){
                            const index=trackFx.parameterIndex(schema,schema.names.indexOf(key),values.length);
                            if(index<0||!Number.isFinite(Number(value)))throw Error(`Invalid ${kind} effect parameter`);
                            values[index]=Number(value);
                        }
                        request.values=values;
                    };
                    if(action==='toggle')request.enabled=!settings.enabled;
                    else if(action==='enable')request.enabled=!!data.enabled;
                    else if(action==='reset')request.reset=true;
                    else if(action==='preset'){
                        if(!schema||!Array.isArray(schema.presets))throw Error(`${noun} effect controls are not ready`);
                        if(meta.letter==='B'){
                            const name=String(data.preset??'');
                            if(!schema.presets.includes(name))throw Error(`Unknown ${kind} reverb preset`);
                            request.preset=name;
                        }else{
                            const index=schema.presets.indexOf(data.preset);
                            if(index<0)throw Error(`Unknown ${kind} effect preset`);
                            request.preset=index+1;
                        }
                    }else if(action==='engine'){
                        if(String(data.engine)!=='convolution')throw Error(`${noun} reverb supports convolution engine only`);
                        request.engine='convolution';
                    }else if(action==='repeats'){
                        request.repeatMode=data.repeatMode;request.repeatCount=data.repeatCount;
                    }else if(action==='width'&&inlineWidth){
                        const band=Number(data.band),edge=Number(data.edge);
                        if(!Number.isInteger(band)||band<1||band>6||!Number.isFinite(edge))
                            throw Error(`Invalid ${kind} EQ bandwidth edit`);
                        request.width={band,edge};
                    }else if(action==='width'){
                        const band=Number(data.band),edge=Number(data.edge);
                        if(!Number.isInteger(band)||band<1||band>6||!Number.isFinite(edge))
                            throw Error(`Invalid ${kind} EQ bandwidth edit`);
                        const curve=await rpc({operation:'equalizer',action:'curve',[`${kind}Id`]:id,band,edge});
                        if(!curve?.ok||!Number.isFinite(curve.bandwidthQ))throw Error(curve?.error||'EQ bandwidth unavailable');
                        applyPatch({[`p${band}Q`]:curve.bandwidthQ});
                    }else if(action==='set'){
                        applyPatch(data.values||(data.parameter!==undefined?{[data.parameter]:Number(data.value)}:{}));
                    }else throw Error(`Unknown ${kind} effect action`);
                    if(!isAlive()||generation()!==gen)throw Error(`${noun} session changed; retry the edit`);
                    const reply=await rpc(withEnvelope({id,expectedRevision:read.chainRevision,...request},gen));
                    if(!reply?.ok)throw Error(reply?.error||effectFallback);
                    cacheReply(id,gen,reply);
                    settleIntent(intent);
                    return reply;
                },intent);
            };
            const makeTarget=(id,meta,mount)=>{
                const target={
                    kind,key:meta.key,document,mount,
                    id:name=>`${kind==='drone'?'native-drone':'native-sampler'}-${id}-${meta.letter}-${name}`,
                    variant:{name:driveSchemas[meta.letter],code:meta.letter,color:meta.color},
                    capabilities:{presets:true,exactRepeats:true,machineEngine:false},
                    identity:s=>`${s?.generation}:${id}`,
                    label:()=>`${current(id)?.name||`${noun} ${id+1}`} — ${meta.name} (${meta.letter})`,
                    state:()=>{const chain=displayChain(id);return chain?trackFx.state(meta,chain):null;},
                    ready:s=>!!s?.audioReady,
                    curve:meta.key==='eq'||meta.key==='compressor'
                        ?()=>rpc({operation:meta.key==='eq'?'equalizer':'compressor',action:'curve',[`${kind}Id`]:id})
                        :undefined,
                    dispatch:(action,data)=>effectRequest(id,meta,action,data),
                    dispatchCommand:request=>effectRequest(id,meta,'repeats',request),
                    repeatOwner:s=>{
                        if(!s?.audioReady)return null;
                        const chain=displayChain(id);
                        return chain?{track:id,epoch:JSON.stringify(chain)}:null;
                    },
                    toggle:element=>{
                        const desired=!!element?.checked;
                        const intent=setIntent(id,meta.letter,desired);
                        return effectRequest(id,meta,'enable',{enabled:desired},intent);
                    },
                    syncField:()=>true
                };
                if(kind==='drone')target.midiBound=()=>false;
                return target;
            };
            const renderPanels=(id,model,config={})=>{
                const name=config.name||model?.name||`${noun} ${id+1}`;
                let scope=scopes.get(id);
                if(!scope){
                    const mount=document.createElement('div');
                    mount.className='effects-grid';
                    mount.style.cssText='grid-column:1 / -1;display:none';
                    mount.dataset.fxScope=kind;
                    if(kind==='drone')mount.dataset.droneId=String(id);else mount.dataset.samplerId=String(id);
                    document.getElementById('fx-controls-container').append(mount);
                    const empty=document.createElement('p');empty.textContent=config.empty||'No effects in chain';
                    mount.append(empty);
                    scope={mount,empty,panels:new Map(),renderedOrder:null};scopes.set(id,scope);
                }
                equalizer.registerScope(`${kind}-${id}`,name,scope.mount);
                const order=orderFor(id,model);
                const letters=trackFx.ordered(order,index);
                const emptyText=order&&!letters.length
                    ?(config.unsupportedEmpty||'No supported effects in this chain; chain positions are preserved')
                    :(config.empty||'No effects in chain');
                if(scope.empty.textContent!==emptyText)scope.empty.textContent=emptyText;
                let changed=false;
                for(const [letter,panel] of [...scope.panels])if(!letters.includes(letter)){
                    panel.destroy?.();panel.module?.remove?.();scope.panels.delete(letter);changed=true;
                }
                for(const letter of letters){
                    const meta=index.get(letter);if(!meta)continue;
                    let panel=scope.panels.get(letter);
                    if(!panel){
                        const target=makeTarget(id,meta,scope.mount);
                        panel=window.AionCreateEffectPanel({key:meta.panelKey||meta.key,target,rpc,
                            current:()=>snapshot(),notify});
                        if(panel.commandStarted||panel.commandSettled){
                            target.dispatchCommand=request=>{
                                panel.commandStarted?.(request);
                                return Promise.resolve(effectRequest(id,meta,'repeats',request))
                                    .finally(()=>panel.commandSettled?.(request));
                            };
                        }
                        scope.panels.set(letter,panel);changed=true;
                    }
                    window.AionFxNavigation?.addReturn(panel.module,config.returnSource?.(id),
                        `Return to ${name}`);
                }
                const renderedOrder=letters.join('');
                if(changed||scope.renderedOrder!==renderedOrder){
                    for(const letter of letters)scope.mount.append(scope.panels.get(letter).module);
                    scope.renderedOrder=renderedOrder;
                }
                for(const letter of letters)scope.panels.get(letter).update();
                if(scope.empty.hidden!==(scope.panels.size>0))scope.empty.hidden=scope.panels.size>0;
                return scope;
            };
            const renderLinks=(id,root,model,info={})=>{
                const chainView=view(id),chain=applyIntents(id,chainView.chain);
                const order=orderFor(id,model,chainView);
                const name=model?.name||`${noun} ${id+1}`;
                if(kind==='drone'){
                    const container=root?.querySelector?.('[data-drone-fx-links]');
                    if(!container)return;
                    if(container.dataset.order!==order){
                        container.dataset.order=order;container.replaceChildren();
                        for(const letter of new Set(order)){
                            const meta=index.get(letter),holder=document.createElement('span');
                            if(!meta){
                                holder.style.cssText='color:#f66;white-space:nowrap;margin-right:8px';
                                holder.dataset.droneFxUnavailable=letter;
                                const toggle=document.createElement('input');toggle.type='checkbox';toggle.disabled=true;
                                toggle.setAttribute('aria-label',`${letter} is not available on drones`);
                                const link=document.createElement('button');link.type='button';link.className='effect-link';link.textContent=letter;
                                link.disabled=true;link.style.cssText='color:inherit;text-decoration:none;border:0;background:transparent;padding:0;cursor:not-allowed;font:inherit';
                                link.title=`${letter} is not available for drone FX; its chain position is preserved`;
                                holder.append(toggle,link);container.append(holder);continue;
                            }
                            holder.style.cssText=`color:${meta.color};white-space:nowrap;margin-right:8px`;
                            const toggle=document.createElement('input');toggle.type='checkbox';toggle.dataset.droneFx=letter;
                            toggle.addEventListener('change',()=>{
                                const desired=!!toggle.checked;
                                const intent=setIntent(id,letter,desired);
                                return effectRequest(id,meta,'enable',{enabled:desired},intent);
                            });
                            const link=document.createElement('button');link.type='button';link.className='effect-link';link.textContent=meta.toggle;
                            link.style.cssText='color:inherit;text-decoration:underline;border:0;background:transparent;padding:0;cursor:pointer;font:inherit';
                            link.dataset.droneFxLink=letter;link.title=`Open ${meta.name} controls for ${name}`;
                            link.addEventListener('click',()=>info.onOpen?.(letter));
                            holder.append(toggle,link);container.append(holder);
                        }
                    }
                    for(const holder of container.children||[]){
                        const toggle=holder.children?.[0],link=holder.children?.[1];
                        const letter=toggle?.dataset?.droneFx,meta=index.get(letter);
                        if(!meta)continue;
                        toggle.checked=!!trackFx.entry(chain,meta)?.enabled;
                        const label=`Toggle ${meta.name} for ${name}`;
                        if(toggle.getAttribute?.('aria-label')!==label)toggle.setAttribute('aria-label',label);
                        if(link){
                            const linkLabel=`Go to ${meta.name} controls for ${name}`;
                            if(link.getAttribute?.('aria-label')!==linkLabel)link.setAttribute('aria-label',linkLabel);
                            if(link.title!==`Open ${meta.name} controls for ${name}`)link.title=`Open ${meta.name} controls for ${name}`;
                        }
                    }
                    return;
                }
                const container=root?.querySelector?.(`[data-sampler-fx-links="${id}"]`);
                if(!container)return;
                if(container.dataset.order!==order){
                    container.dataset.order=order;container.replaceChildren();
                    const addHolder=(letter,meta)=>{
                        const holder=document.createElement('span');
                        holder.className='sampler-fx-link';holder.style.cssText='white-space:nowrap';
                        const toggle=document.createElement('input');toggle.type='checkbox';
                        toggle.dataset.samplerFx=letter==='R'?'reverse':letter;
                        const link=document.createElement('button');link.type='button';link.className='effect-link';
                        if(!meta){
                            holder.style.color='#f66';holder.dataset.unavailable='true';
                            toggle.disabled=true;
                            toggle.setAttribute('aria-label',`${id} ${letter} is not available on samplers`);
                            toggle.title=`${letter} is not available for sampler FX; its chain position is preserved`;
                            link.textContent=letter;link.disabled=true;
                            link.style.cssText='color:inherit;text-decoration:none;border:0;background:transparent;padding:0;cursor:not-allowed;font:inherit';
                            link.setAttribute('aria-label',`Sampler ${id+1} ${letter} unavailable`);
                            holder.append(toggle,link);container.append(holder);return;
                        }
                        holder.style.color=meta.color;
                        holder.dataset.letter=letter;holder.dataset.effectKey=meta.key;
                        toggle.dataset.letter=letter;
                        toggle.title=`Toggle ${meta.label||meta.toggle||meta.name}`;
                        link.textContent=meta.letter==='R'?'Rvers':(meta.toggle||meta.name);
                        link.style.cssText='color:inherit;text-decoration:underline;border:0;background:transparent;padding:0;cursor:pointer;font:inherit';
                        link.dataset.samplerFxLink=letter;
                        toggle.addEventListener('change',()=>{
                            if(!(info.canEdit?info.canEdit():true)){
                                if(info.onDisabled)info.onDisabled();
                                return;
                            }
                            const desired=!!toggle.checked;
                            if(letter==='R'){
                                const intent=setIntent(id,'R',desired);
                                return request(id,{action:'chainSet',effect:'reverse',enabled:desired},intent);
                            }else{
                                const intent=setIntent(id,letter,desired);
                                return effectRequest(id,meta,'enable',{enabled:desired},intent);
                            }
                        });
                        link.addEventListener('click',event=>{
                            event?.stopPropagation?.();
                            if(letter==='R'){
                                if(typeof toggle.focus==='function')toggle.focus({preventScroll:true});
                                root?.scrollIntoView?.({block:'nearest',behavior:'instant'});
                            }else info.onOpen?.(letter);
                        });
                        holder.append(toggle,link);container.append(holder);
                    };
                    addHolder('R',{letter:'R',name:'Reverse',label:'Reverse',toggle:'Rvers',color:'white'});
                    for(const letter of new Set(order))addHolder(letter,index.get(letter)||null);
                }
                const audioReady=!!snapshot()?.audioReady;
                for(const holder of container.children||[]){
                    const toggle=holder.children?.[0],link=holder.children?.[1];
                    const letter=toggle?.dataset?.samplerFx;
                    if(!letter)continue;
                    const disabled=!audioReady;
                    toggle.disabled=disabled||holder.dataset.unavailable==='true';
                    if(letter==='reverse'){
                        toggle.checked=!!chain?.reverse;
                        toggle.setAttribute('aria-label',`Sampler ${id+1} chain Reverse`);
                        if(link){
                            link.setAttribute('aria-label',`Sampler ${id+1} chain Reverse`);
                            link.disabled=disabled;
                        }
                        continue;
                    }
                    const meta=index.get(letter);if(!meta)continue;
                    const entry=trackFx.entry(chain,meta);
                    toggle.checked=!!entry?.enabled;
                    toggle.dataset.placed=entry?'true':'false';
                    toggle.setAttribute('aria-label',`Sampler ${id+1} ${meta.name} enabled`);
                    toggle.title=`Toggle ${meta.name}`;
                    if(link){
                        link.disabled=disabled||!entry;
                        link.dataset.placed=entry?'true':'false';
                        link.title=entry?`Go to ${meta.name} controls`:`${meta.name} is not in the sampler chain`;
                        link.setAttribute('aria-label',entry
                            ?`Go to Sampler ${id+1} ${meta.name} controls`
                            :`Sampler ${id+1} ${meta.name} is not in the FX chain`);
                    }
                }
            };
            const chainPresetCatalog=snap=>trackFx.chainPresetCatalog(snap===undefined?snapshot():snap,{index,plural,target:kind});
            const applyChainPreset=(id,value)=>{
                const choice=chainPresetCatalog().find(entry=>entry.value===value);
                if(!choice){const error=`Unknown ${kind} chain preset`;if(typeof notify==='function')notify(error);return Promise.resolve({ok:false,error});}
                if(choice.disabled){if(typeof notify==='function')notify(choice.title);return Promise.resolve({ok:false,error:choice.title});}
                const fields=choice.kind==='factory'
                    ?{action:'chainPreset',preset:choice.name,...(choice.curated?{curated:true}:{})}
                    :{action:'chainPresetById',presetId:choice.id};
                return request(id,fields,null,`${noun} chain preset rejected`);
            };
            const prune=(ids,onRemoved)=>{
                const keep=new Set(ids);
                let changed=false;
                for(const [id,scope] of [...scopes])if(!keep.has(id)){
                    for(const panel of scope.panels.values())panel.destroy?.();
                    scope.mount?.remove?.();
                    scopes.delete(id);replies.delete(id);queues.delete(id);intents.delete(id);
                    equalizer?.unregisterScope?.(`${kind}-${id}`);
                    onRemoved?.(id);changed=true;
                }
                return changed;
            };
            return {view,cacheReply,displayChain,orderFor,request,effectRequest,target:makeTarget,
                renderPanels,renderLinks,chainPresetCatalog,applyChainPreset,prune};
        }
    };
    window.AionTrackFx=Object.freeze(trackFx);
    // Native EQ preset values, matching source/core/EqSettings.cpp. The input
    // placement stores its preset name/ID natively; this table validates names
    // before the shared regular panel sends the existing placement command.
    const eqPresetDefaults={lcFreq:20,lsFreq:100,lsGain:0,p1Freq:1000,p1Gain:0,p1Q:.707,p2Freq:500,p2Gain:0,p2Q:.707,p3Freq:1000,p3Gain:0,p3Q:.707,p4Freq:2000,p4Gain:0,p4Q:.707,p5Freq:4000,p5Gain:0,p5Q:.707,p6Freq:8000,p6Gain:0,p6Q:.707,hsFreq:5000,hsGain:0,hcFreq:20000};
    const eqPresetOverrides={
        'Drums':{lcFreq:30,lsFreq:80,lsGain:3,p1Freq:400,p1Gain:-4,p1Q:1,hsFreq:8000,hsGain:3,hcFreq:18000},
        'Low End Clean':{lcFreq:40,lsFreq:120,lsGain:-2,p1Freq:300,p1Gain:-4,p1Q:.7,hsFreq:5000,hsGain:0,hcFreq:22000},
        'Vocal Presence':{lcFreq:100,lsFreq:200,lsGain:-2,p1Freq:3000,p1Gain:3,p1Q:.7,hsFreq:10000,hsGain:2,hcFreq:20000},
        'De-Ess & Clean':{lcFreq:90,lsFreq:200,lsGain:0,p1Freq:1000,p1Gain:-4,p1Q:2,hsFreq:5000,hsGain:0,hcFreq:20000},
        'Guitar':{lcFreq:80,lsFreq:150,lsGain:0,p1Freq:2500,p1Gain:3,p1Q:.7,hsFreq:6000,hsGain:0,hcFreq:12000},
        'Master Air':{lcFreq:30,lsFreq:100,lsGain:0,p1Freq:1000,p1Gain:0,p1Q:.7,hsFreq:12000,hsGain:3,hcFreq:22000},
        'Bass':{lcFreq:30,lsFreq:80,lsGain:4,p1Freq:300,p1Gain:-3,p1Q:1,hsFreq:2000,hsGain:0,hcFreq:5000},
        'Radio':{lcFreq:300,lsFreq:400,lsGain:-12,p1Freq:1500,p1Gain:8,p1Q:2,hsFreq:4000,hsGain:-12,hcFreq:5000},
        'Synth Pad':{lcFreq:50,lsFreq:120,lsGain:1,p1Freq:800,p1Gain:-2,p1Q:.7,hsFreq:8000,hsGain:2,hcFreq:16000},
        'Telephone':{lcFreq:400,lsFreq:500,lsGain:-6,p1Freq:2000,p1Gain:4,p1Q:1.5,hsFreq:3000,hsGain:-8,hcFreq:4000}
    };
    window.AionEqPresetValues=name=>{
        const overlay=eqPresetOverrides[name];
        return overlay?{...eqPresetDefaults,...overlay}:null;
    };
    window.AionCreateEffectPanel=({key,...options})=>{
        const entry=catalog.find(item=>item.key===key);
        if(!entry)throw Error('Unknown regular effect panel: '+key);
        const factory=window[entry.panel];
        if(typeof factory!=='function')throw Error('Regular effect panel unavailable: '+key);
        return factory(options);
    };
    const presets=['Drums','Low End Clean','Vocal Presence','De-Ess & Clean','Guitar','Master Air','Bass','Radio','Synth Pad','Telephone'];
 (window.AionEffectUiSchemas ||= {}).eq={names:Object.keys(eqPresetDefaults),presets,defaults:Object.values(eqPresetDefaults)};
    const groups=[[
        ['Cut','lcFreq',20,500,20],['ShF','lsFreq',40,1000,100],['ShG','lsGain',-24,24,0],
        ['P1 F','p1Freq',60,4000,1000],['P1 G','p1Gain',-24,24,0],['P1 Q','p1Q',.1,10,.707]
    ],[
        ['P2 F','p2Freq',100,4000,500],['P2 G','p2Gain',-24,24,0],['P2 Q','p2Q',.1,10,.707],
        ['P3 F','p3Freq',200,6000,1000],['P3 G','p3Gain',-24,24,0],['P3 Q','p3Q',.1,10,.707],
        ['P4 F','p4Freq',400,8000,2000],['P4 G','p4Gain',-24,24,0],['P4 Q','p4Q',.1,10,.707]
    ],[
        ['P5 F','p5Freq',1000,12000,4000],['P5 G','p5Gain',-24,24,0],['P5 Q','p5Q',.1,10,.707],
        ['P6 F','p6Freq',2000,16000,8000],['P6 G','p6Gain',-24,24,0],['P6 Q','p6Q',.1,10,.707],
        ['ShF','hsFreq',1500,20000,5000],['ShG','hsGain',-24,24,0],['Cut','hcFreq',3000,22000,20000]
    ]];
    const bands=[['LC','lcFreq',null],['LS','lsFreq','lsGain'],...Array.from({length:6},(_,i)=>[`P${i+1}`,`p${i+1}Freq`,`p${i+1}Gain`]),['HS','hsFreq','hsGain'],['HC','hcFreq',null]];
    const clamp=(v,a,b)=>Math.max(a,Math.min(b,v));
    window.AionEqualizerPanel=({target,rpc,current,notify})=>{
        const doc=target.document||document;
        const id=name=>target.id?target.id(name):name;
        const mount=target.mount||doc.getElementById('fx-controls-container');
        let alive=true,selected=2,serial=0,curveBusy=false,curveKey='',curve=null,drag=null,dirty=true,drawAt=0,lastOwner=null,presetSerial=0,presetRejected=null,inputPreset=null,inputPresetBase='',inputEditSerial=0;
        const controls=new Map(),windowListeners=[];
        const onWindow=(type,handler)=>{window.addEventListener(type,handler);windowListeners.push([type,handler]);};
        const module=doc.createElement('div');module.className='retro-module';module.style.borderColor='#4fd';
        module.dataset.fxScope=target.kind||'loop';module.dataset.effectKey=target.key||'eq';
        if(target.kind==='input'){module.dataset.inputId=String(target.inputId);module.dataset.inputSlot=String(target.slot);}
        module.innerHTML=`<div class="module-header" style="color:#4fd"><span id="${id('native-eq-title')}">EQ (10-Band) (Q)</span><label><input id="${id('native-eq-enabled')}" type="checkbox"> eQ</label></div><div class="module-content"><div class="effect-preset-row effect-preset-row-wide"><select id="${id('sel_eq')}" class="effect-preset-select" aria-label="EQ Preset"><option value="">Load Preset...</option></select><button id="${id('native-eq-reset')}" type="button">RESET</button></div><canvas id="${id('eqCanvas')}" class="eq-canvas" width="600" height="240" tabindex="0" role="application" aria-label="EQ curve: click a point, drag frequency and gain; horizontal handles edit bandwidth. Arrow keys move selected point, brackets change Q."></canvas><div id="${id('native-eq-point')}" style="font-size:10px;color:#4fd;min-height:2em"></div><div id="${id('native-eq-controls')}" style="display:grid;grid-template-columns:1fr 1fr 1fr;gap:12px"></div></div>`;
        mount.append(module);
        const byId=name=>module.querySelector('#'+id(name));
        const canvas=byId('eqCanvas'),context=canvas.getContext('2d'),preset=byId('sel_eq'),enabled=byId('native-eq-enabled'),readout=byId('native-eq-point'),titleEl=byId('native-eq-title'),reset=byId('native-eq-reset'),bandSelect=doc.createElement('select');
        canvas.style.cssText='width:100%;height:180px;touch-action:none;background:#000;cursor:crosshair';
        bandSelect.id=id('native-eq-band');bandSelect.setAttribute('aria-label','EQ point');
        bands.forEach(([label],i)=>bandSelect.add(new Option(label,String(i))));bandSelect.value=String(selected);readout.before(bandSelect);
        bandSelect.addEventListener('change',()=>{selected=Number(bandSelect.value);dirty=true;});
        for(const title of presets)preset.add(new Option(title,title));
        const storedPreset=()=>String(target.state(current())?.preset??'');
        const send=(action,data={},key)=>{
            dirty=true;
            const inputEdit=target.kind==='input'&&action!=='preset';
            if(inputEdit){inputPreset='';inputPresetBase=storedPreset();++inputEditSerial;}
            if(target.onEdit)target.onEdit();
            const pending=target.dispatch(action,data,key);
            if(inputEdit){
                const editSerial=inputEditSerial,owner=target.identity(current());
                const settle=reply=>{
                    if(!alive||editSerial!==inputEditSerial||owner!==target.identity(current()))return;
                    if(!reply?.ok&&inputPreset===''){inputPreset=null;inputPresetBase='';}
                    update();
                };
                if(pending&&typeof pending.then==='function')pending.then(settle);
                else settle(pending);
            }
            return pending;
        };
        const presetChange=async()=>{
            if(!preset.value)return;
            const owner=target.identity(current()),s=++presetSerial;presetRejected=null;
            const chosen=preset.value;
            if(target.kind==='input'){inputPreset=chosen;inputPresetBase=storedPreset();++inputEditSerial;}
            const pending=send('preset',{preset:chosen});
            if(target.kind==='input'){
                const settle=reply=>{
                    if(!alive||s!==presetSerial||owner!==target.identity(current()))return;
                    if(reply?.ok){update();}
                    else {inputPreset=null;inputPresetBase='';presetRejected=owner;update();}
                };
                if(pending&&typeof pending.then==='function'){const reply=await pending;settle(reply);}
                else settle(pending);
            }
        };
        preset.addEventListener('change',()=>{presetChange();});
        enabled.addEventListener('change',()=>{if(target.toggle)target.toggle(enabled);else send('toggle');});
        reset.addEventListener('click',()=>send('reset'));
        for(const [index,group] of groups.entries()){
            const col=document.createElement('div');col.style.cssText='border:1px solid #222;padding:2px';
            const heading=document.createElement('div');heading.textContent=['LOWS','MIDS','HIGHS'][index];heading.style.cssText=`text-align:center;color:${['#0f0','#ff0','#0ff'][index]};border-bottom:1px solid #222`;col.append(heading);
            for(const [label2,name,min,max,initial] of group){
                const row=document.createElement('div'),text=document.createElement('label'),input=document.createElement('input'),value=document.createElement('span');
                row.style.cssText='display:flex;align-items:center;font-size:9px;margin-bottom:20px';text.textContent=label2;text.style.cssText='width:24px;color:#888';
                input.id=id('eq'+name[0].toUpperCase()+name.slice(1));text.htmlFor=input.id;input.type='range';input.min=min;input.max=max;input.step=name.endsWith('Freq')?1:name.endsWith('Gain')?.1:.01;input.value=initial;input.style.cssText='width:100%;min-width:20px;margin:8px 4px';
                value.id=input.id+'Val';value.style.cssText='width:38px;text-align:right';
                const edit=new window.AionMidiSliderEdit(input);
                input.addEventListener('input',()=>{value.textContent=input.value;send('set',{values:{[name]:Number(input.value)}},`eq:${name}`);});
                input.addEventListener('dblclick',()=>{input.value=initial;send('set',{values:{[name]:initial}},`eq:${name}`);});
                controls.set(name,{input,value,edit});row.append(text,input,value);col.append(row);
            }module.querySelector('#'+id('native-eq-controls')).append(col);
        }
        const positions=()=>{
            const values=target.state(current())?.values;if(!values)return [];
            const maximum=curve?.maximum??Math.min(22000,(current()?.sampleRate??48000)*.5*(1-1e-6));
            return bands.map(([label,f,g])=>({label,f,g,x:Math.log(clamp(values[f],10,maximum)/10)/Math.log(maximum/10)*canvas.width,y:(24-(g?values[g]:0))/48*canvas.height}));
        };
        const pointAt=e=>{const r=canvas.getBoundingClientRect();return {x:(e.clientX-r.left)*canvas.width/r.width,y:(e.clientY-r.top)*canvas.height/r.height};};
        const frequency=x=>10*Math.pow((curve?.maximum??22000)/10,clamp(x/canvas.width,0,1));
        function move(e){
            if(!drag)return;const p=pointAt(e),b=bands[selected];
            if(drag.edge){send('width',{band:selected-1,edge:frequency(p.x)},'eq:graph');return;}
            const fine=e.shiftKey?.1:1,dx=(p.x-drag.x)*fine,dy=(p.y-drag.y)*fine,values={};
            if(!e.altKey)values[b[1]]=clamp(frequency(drag.start.x+dx),10,22000);
            if(b[2]&&!e.ctrlKey)values[b[2]]=clamp(24-(drag.start.y+dy)/canvas.height*48,-24,24);
            if(Object.keys(values).length)send('set',{values},'eq:graph');
        }
        const finish=e=>{if(!drag)return;if(e?.type==='pointerup')move(e);drag=null;dirty=true;};
        canvas.addEventListener('pointerdown',e=>{
            if(e.button!==0||e.isPrimary===false)return;const p=pointAt(e),points=positions();if(!points.length)return;
            const scale=canvas.width/canvas.getBoundingClientRect().width;
            let nearest=selected;for(const [i,b]of points.entries())if(Math.hypot(p.x-b.x,p.y-b.y)<Math.hypot(p.x-points[nearest].x,p.y-points[nearest].y))nearest=i;
            const distance=Math.hypot(p.x-points[nearest].x,p.y-points[nearest].y);let edgeDistance=Infinity;
            if(selected>=2&&selected<=7&&curve?.ranges){const r=curve.ranges[selected-2],sy=points[selected].y;for(const f of r){const x=Math.log(f/10)/Math.log(curve.maximum/10)*canvas.width;edgeDistance=Math.min(edgeDistance,Math.hypot(p.x-x,p.y-sy));}}
            const edge=edgeDistance<distance&&edgeDistance<12*scale;
            if(!edge){if(distance>20*scale)return;selected=nearest;bandSelect.value=String(selected);}
            e.preventDefault();canvas.focus();canvas.setPointerCapture(e.pointerId);drag={x:p.x,y:p.y,start:points[selected],edge};dirty=true;
        });
        canvas.addEventListener('pointermove',move);canvas.addEventListener('pointerup',finish);canvas.addEventListener('pointercancel',finish);canvas.addEventListener('lostpointercapture',finish);
        onWindow('blur',()=>{finish();for(const c of controls.values())c.input.blur();});
        canvas.addEventListener('keydown',e=>{
            const values=target.state(current())?.values;if(!values)return;const b=bands[selected],factor=e.shiftKey?.1:1,patch={};
            if(e.key==='ArrowLeft'||e.key==='ArrowRight')patch[b[1]]=clamp(values[b[1]]*Math.pow(2,(e.key==='ArrowLeft'?-1:1)*factor/12),10,22000);
            else if(b[2]&&(e.key==='ArrowUp'||e.key==='ArrowDown'))patch[b[2]]=clamp(values[b[2]]+(e.key==='ArrowUp'?.1:-.1)*factor,-24,24);
            else if(selected>=2&&selected<=7&&(e.key==='['||e.key===']'))patch[`p${selected-1}Q`]=clamp(values[`p${selected-1}Q`]+(e.key==='['?-.1:.1)*factor,.1,10);
            else return;e.preventDefault();e.stopPropagation();send('set',{values:patch},'eq:graph');
        });
        module.addEventListener('keydown',e=>e.stopPropagation());
        function draw(){
            context.clearRect(0,0,canvas.width,canvas.height);context.strokeStyle='#333';context.lineWidth=1;
            for(const db of [-24,-12,0,12,24]){const y=(24-db)/48*canvas.height;context.beginPath();context.moveTo(0,y);context.lineTo(canvas.width,y);context.stroke();context.fillStyle='#777';context.fillText(`${db}dB`,2,clamp(y,10,canvas.height-2));}
            if(curve){context.strokeStyle='#4fd';context.lineWidth=2;context.beginPath();curve.points.forEach((db,i)=>{const x=i/(curve.points.length-1)*canvas.width,y=clamp((24-db)/48*canvas.height,0,canvas.height);i?context.lineTo(x,y):context.moveTo(x,y);});context.stroke();}
            const points=positions();if(!points.length)return;
            if(selected>=2&&selected<=7&&curve?.ranges){const p=points[selected];context.strokeStyle='#ff0';context.beginPath();for(const [i,f] of curve.ranges[selected-2].entries()){const x=Math.log(f/10)/Math.log(curve.maximum/10)*canvas.width;i?context.lineTo(x,p.y):context.moveTo(x,p.y);context.strokeRect(x-4,p.y-6,8,12);}context.stroke();}
            for(const [i,p]of points.entries()){context.fillStyle=i===selected?'#ff0':'#4fd';context.beginPath();context.arc(p.x,p.y,i===selected?6:4,0,Math.PI*2);context.fill();context.fillText(p.label,p.x+7,p.y-7);}
            const b=bands[selected],v=target.state(current())?.values;
            if(!v)return;
            readout.textContent=`${b[0]}: ${v[b[1]].toFixed(1)} Hz${b[2]?` / ${v[b[2]].toFixed(1)} dB`:''}${selected>=2&&selected<=7?` / Q ${v[`p${selected-1}Q`].toFixed(2)}`:''} · Shift: fine · Alt: gain · Ctrl: frequency`;
        }
        function update(){
            if(!alive)return;
            const s=current(),settings=target.state(s);
            if(!settings)return;
            const owner=target.identity(s),ownerChanged=owner!==lastOwner;
            if(ownerChanged){lastOwner=owner;curve=null;curveKey='';dirty=true;presetRejected=null;if(target.kind==='input'){inputPreset=null;inputPresetBase='';}}
            const forcePreset=presetRejected===owner;
            const ready=target.ready(s),disabled=target.kind==='input'&&!ready;
            titleEl.textContent=target.label(s);
            enabled.checked=!!settings.enabled;enabled.disabled=disabled;
            const supportsPresets=target.capabilities?.presets!==false;
            if(!supportsPresets){
                preset.value='';preset.disabled=true;preset.title='Presets are unavailable for this input effect';
            }else{
                preset.disabled=disabled;
                if(target.kind==='input'){
                    const stored=String(settings.preset??'');
                    if(inputPreset!==null&&(stored===inputPreset||stored!==inputPresetBase)){inputPreset=null;inputPresetBase='';}
                    preset.value=inputPreset!==null?inputPreset:stored;
                }else if(target.syncField?target.syncField(preset,ownerChanged,forcePreset):true)preset.value=settings.preset??'';
            }
            reset.disabled=disabled;
            for(const [name,c]of controls){
                const v=settings.values?.[name]??Number(c.input.value);
                if(target.kind==='input'){
                    if(ownerChanged)c.input.value=v;
                    c.edit.update(v,false);
                    c.value.textContent=Number(c.input.value).toFixed(name.endsWith('Freq')?0:name.endsWith('Q')?2:1);
                    c.input.disabled=disabled;
                }else{
                    c.input.min=Math.min(Number(c.input.min),v);c.input.max=Math.max(Number(c.input.max),v);c.edit.update(v,true);
                    c.value.textContent=Number(v).toFixed(name.endsWith('Freq')?0:name.endsWith('Q')?2:1);
                }
            }
            bandSelect.disabled=disabled;
            const key=JSON.stringify([owner,settings.values]);
            if(target.curve&&!curveBusy&&key!==curveKey&&Date.now()-drawAt>=100){
                curveBusy=true;drawAt=Date.now();const requestOwner=owner,requestValues=JSON.stringify(settings.values);
                target.curve(s).then(reply=>{
                    if(!alive||target.identity(current())!==requestOwner||JSON.stringify(target.state(current())?.values)!==requestValues)return;
                    if(!reply?.ok)throw Error(reply?.error||'EQ curve unavailable');curve=reply;curveKey=key;dirty=true;
                }).catch(e=>{if(alive)notify(e.message);}).finally(()=>{curveBusy=false;});
            }
            if(dirty){draw();dirty=false;}
        }
        const reveal=()=>{const sticky=doc.querySelector('.sticky-top');canvas.style.scrollMarginTop=`${Math.ceil(sticky?.getBoundingClientRect().height||0)+16}px`;canvas.scrollIntoView({block:'start',behavior:'instant'});};
        onWindow('pagehide',()=>{alive=false;++serial;drag=null;});
        const destroy=()=>{
            alive=false;++serial;drag=null;curve=null;
            for(const [type,handler]of windowListeners)if(typeof window.removeEventListener==='function')window.removeEventListener(type,handler);
            windowListeners.length=0;
            for(const c of controls.values())c.edit.destroy?.();
        };
        return {module,update,reveal,destroy,dragging:()=>!!drag,setSelectedBand:value=>{selected=value;bandSelect.value=String(value);dirty=true;}};
    };
    // One navigation path for regular loop, input and drone effect panels.
    window.AionFxNavigation={
        reveal(element){
            if(!element)return;
            const workspace=element.closest?.('.workspace-panel');
            const index=['ws-loops','ws-drone','ws-tracker','ws-live','ws-inputs-plugins'].indexOf(workspace?.id);
            if(index===4)window.AionInputsPlugins?.showInputsSubtab?.();
            if(index>=0&&!workspace.classList.contains('active')){
                document.querySelectorAll('.main-tab-btn')[index]?.click();
            }
            element.style.scrollMarginTop=`${Math.ceil(document.querySelector('.sticky-top')?.getBoundingClientRect().height||0)+16}px`;
            element.scrollIntoView({block:'start',behavior:'instant'});
        },
        addReturn(module,source,label){
            if(!module)return;
            const header=module.querySelector?.('.module-header');
            if(!header)return;
            const existing=header.querySelector?.('[data-fx-return]')
                ||Array.from(header.children||[]).find(child=>child.dataset?.fxReturn);
            if(existing){
                existing._aionReturnSource=source;
                const currentLabel=typeof existing.getAttribute==='function'?existing.getAttribute('aria-label'):existing['aria-label'];
                if(currentLabel!==label)existing.setAttribute?.('aria-label',label);
                return;
            }
            const back=document.createElement('button');back.type='button';back.className='small';back.dataset.fxReturn='true';
            back.textContent='BACK TO TRACK';back.setAttribute('aria-label',label);
            back._aionReturnSource=source;
            back.addEventListener('click',event=>{event.stopPropagation();this.reveal(back._aionReturnSource?.());});header.append(back);
        }
    };
    window.AionEqualizerUI=({rpc,enqueue,current,notify})=>{
        let track=0,inputId=null,externalScope=null,alive=true,selectionSequence=0,selectionPending=false,selectionFence=0;
        const tabs=document.getElementById('fx-tabs-container'),container=document.getElementById('fx-controls-container');
        // Focused Effects Controls tabs keep native Enter/Space activation local.
        tabs.addEventListener('keydown',event=>{
            if((event.key==='Enter'||event.key===' '||event.code==='Space')&&event.target?.closest?.('button.tab-btn'))event.stopPropagation();
        });
        const toggles=[],loopTabs=[],inputTabs=new Map(),externalScopes=new Map();
        let inputTabKey='';
        const target={
            kind:'loop',key:'eq',document:document,id:name=>name,mount:container,capabilities:{presets:true},
            label:()=>`Loop ${track+1} — EQ (10-Band) (Q)`,
            identity:s=>`${s?.generation??0}:${track}`,
            state:s=>s?.tracks?.[track]?.equalizer,
            ready:s=>!!s?.audioReady,
            dispatch:(action,data={},key)=>{enqueue(track,{action,...data},key);},
            curve:()=>rpc({operation:'equalizer',action:'curve',track}),
            midiBound:()=>true,
            syncField:()=>true
        };
        const panel=window.AionEqualizerPanel({target,rpc,current,notify});
        const select=id=>{
            if(panel.dragging())return;inputId=null;externalScope=null;const owner=++selectionSequence;selectionPending=true;
            track=id;update();
            rpc({operation:'midiConfig',action:'eqTrack',track:id}).then(reply=>{
                if(!alive||owner!==selectionSequence)return;if(!reply.ok)throw Error(reply.error);
                selectionFence=reply.revision;selectionPending=false;
            }).catch(e=>{if(alive&&owner===selectionSequence){selectionPending=false;selectionFence=0;notify(e.message);}});
        };
        // FX_SCOPE_UI_BEGIN
        for(let i=0;i<20;++i){const b=document.createElement('button');b.className='tab-btn';b.textContent=`Loop ${i+1}`;b.addEventListener('click',()=>select(i));tabs.append(b);loopTabs.push(b);}
        function selectInput(id){
            if(panel.dragging())return;
            if(!inputTabs.has(id))return;
            externalScope=null;inputId=id;update();
        }
        function syncInputTabs(s){
            const inputs=Array.isArray(s?.mixer?.inputs)?s.mixer.inputs:[];
            const ids=inputs.filter(input=>input&&Number.isInteger(input.inputId)).map(input=>input.inputId);
            const key=ids.join(',');
            if(key===inputTabKey)return;
            inputTabKey=key;
            for(const button of inputTabs.values())button.remove();
            inputTabs.clear();
            if(inputId!==null&&!ids.includes(inputId))inputId=null;
            for(const id of ids){
                const button=document.createElement('button');
                button.className='tab-btn fx-input-tab';
                button.id=`native-fx-tab-input-${id}`;
                button.type='button';
                button.dataset.fxScope='input';
                button.dataset.inputId=String(id);
                button.textContent=`INPUT ${id}`;
                button.title=`INPUT ${id} effects controls`;
                button.setAttribute('aria-label',`InputId ${id} input effects controls`);
                button.addEventListener('click',()=>{selectInput(id);});
                tabs.append(button);inputTabs.set(id,button);
            }
        }
        function applyScope(){
            const panelElement=document.getElementById('native-input-fx-panel');
            const inputScope=inputId!==null;
            const extra=externalScopes.get(externalScope);
            for(const child of [...container.children]){
                if(extra)child.style.display=child===extra.mount?'grid':'none';
                else if(child.dataset?.fxScope==='drone'||child.dataset?.fxScope==='sampler')child.style.display='none';
                else if(child===panelElement)child.style.display=inputScope?'block':'none';
                else {
                    child.style.display=inputScope?'none':'';
                    const source=child.id==='native-afx-module'
                        ?()=>document.getElementById(`loop-${Number(document.getElementById('native-afx-track')?.value??track)}`)
                        :()=>document.getElementById(`loop-${track}`);
                    window.AionFxNavigation.addReturn(child,source,'Return to selected loop track');
                }
            }
            loopTabs.forEach((button,index)=>button.classList.toggle('active',externalScope===null&&inputId===null&&index===track));
            for(const [id,button] of inputTabs)button.classList.toggle('active',externalScope===null&&inputId===id);
            for(const [key,scope]of externalScopes)scope.button.classList.toggle('active',key===externalScope);
        }
        function registerScope(key,label,mount){
            let scope=externalScopes.get(key);
            if(!scope){
                const button=document.createElement('button');button.type='button';button.className='tab-btn fx-drone-tab';button.dataset.fxScope=key.startsWith('sampler-')?'sampler':'drone';
                button.id=`native-fx-tab-${key}`;button.addEventListener('click',()=>selectScope(key));tabs.append(button);
                scope={button,mount};externalScopes.set(key,scope);
            }
            if(scope.button.textContent!==label)scope.button.textContent=label;
            const accessible=`${label} effects controls`;
            if(scope.button.getAttribute?.('aria-label')!==accessible)scope.button.setAttribute('aria-label',accessible);
        }
        function unregisterScope(key){
            const scope=externalScopes.get(key);if(!scope)return;
            scope.button.remove();externalScopes.delete(key);
            if(externalScope===key){externalScope=null;update();}
        }
        function selectScope(key){
            if(panel.dragging()||!externalScopes.has(key))return false;
            inputId=null;externalScope=key;update();return true;
        }
        // FX_SCOPE_UI_END
        function bindRow(row,id){
            const input=row.querySelector(`input[id$="-${id}-eq"]`);if(!input)return;
            input.disabled=false;input.dataset.nativeControl='true';input.title='Toggle eQ';
            input.addEventListener('change',e=>{e.stopPropagation();enqueue(id,{action:'toggle'});select(id);});
            const label=input.nextElementSibling;if(label){label.title='EQ controls';label.addEventListener('click',e=>{e.stopPropagation();select(id);panel.reveal();});}
            const fx=[...row.querySelectorAll('button')].find(b=>b.textContent.trim()==='FX');if(fx){fx.disabled=false;fx.dataset.nativeControl='true';fx.addEventListener('click',e=>{e.stopPropagation();select(id);panel.reveal();});}
            toggles.push({input,track:id});
        }
        function update(){
            const s=current();if(!alive||!s)return;
            if(!selectionPending&&!panel.dragging()&&Number.isInteger(s?.midi?.eqTrack)&&s.midi.revision>=selectionFence&&s.midi.eqTrack!==track){
                track=s.midi.eqTrack;
            }
            loopTabs.forEach((button,index)=>{
                const label=s.tracks?.[index]?.name||`Loop ${index+1}`;
                if(button.textContent!==label)button.textContent=label;
            });
            syncInputTabs(s);applyScope();panel.update();
            for(const t of toggles){t.input.checked=!!s.tracks?.[t.track]?.equalizer?.enabled;t.input.disabled=!s.audioReady;}
        }
        window.addEventListener('pagehide',()=>{alive=false;++selectionSequence;});
        return {bindRow,select,selectedTrack:()=>track,selectedInputId:()=>inputId,selectInput,registerScope,unregisterScope,selectScope,selectedScope:()=>externalScope,update};
    };
})();
