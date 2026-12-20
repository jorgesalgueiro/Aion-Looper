// MIDI configuration only. Performance dispatch and timers stay in C++.
(()=>{
window.AionMidiMode = class {
    constructor(){this.sequence=0;this.pending=false;this.fence=null;this.last=-1;}
    begin(){this.pending=true;this.fence=null;return ++this.sequence;}
    ack(sequence,revision){if(sequence===this.sequence)this.fence=revision;}
    fail(sequence){if(sequence===this.sequence){this.pending=false;this.last=-1;}}
    observe(view){if(this.pending&&(this.fence===null||view.revision<this.fence))return null;this.pending=false;if(view.modeRevision===this.last)return null;this.last=view.modeRevision;return ['normal','overdub','substitute'][view.mode];}
};
window.AionMidiEqParameters=['lcFreq','lsFreq','lsGain',...Array.from({length:6},(_,i)=>[`p${i+1}Freq`,`p${i+1}Gain`,`p${i+1}Q`]).flat(),'hsFreq','hsGain','hcFreq'];
window.AionMidiCompressorParameters=['threshold','ratio','knee','attack','release','gain','mix'];
window.AionMidiArpParameters=['time','repetitions','mix','amplitude','range','humanize','scale','panSpeed','panDepth'];
window.AionMidiDriveParameters=[...['amount','shape','tone','volume','mix'].map(p=>['distortion',p]),...['drive','tone','volume','mix'].map(p=>['overdrive',p]),...['gain','bias','tone','volume','mix'].map(p=>['fuzz',p])];
window.AionMidiDelayParameters=['time','repetitions','damp','mix','panSpeed','panDepth'];
window.AionMidiSliderTarget=id=>{const drive=window.AionMidiDriveParameters.findIndex(([effect,p])=>id===effect+p[0].toUpperCase()+p.slice(1));if(drive>=0)return 133+drive;const arp=window.AionMidiArpParameters.findIndex(p=>id==='arpDelay'+p[0].toUpperCase()+p.slice(1));if(arp>=0)return 124+arp;const comp=window.AionMidiCompressorParameters.findIndex(p=>id==='compressor'+p[0].toUpperCase()+p.slice(1));if(comp>=0)return 117+comp;const eq=window.AionMidiEqParameters.findIndex(p=>id==='eq'+p[0].toUpperCase()+p.slice(1));if(eq>=0)return 93+eq;const live=/^live_mm_slider_l_(\d+)$/.exec(id);if(live)return Number(live[1])<20?33+Number(live[1]):-1;const m=/^loop-(vol|pan)-slider-(\d+)$/.exec(id);return m&&Number(m[2])<20?(m[1]==='vol'?33:53)+Number(m[2]):-1;};
const previousSliderTarget=window.AionMidiSliderTarget;
window.AionMidiSliderTarget=id=>{const delay=window.AionMidiDelayParameters.findIndex(p=>id==='delay'+p[0].toUpperCase()+p.slice(1));return delay>=0?147+delay:previousSliderTarget(id);};
// Conservative B surface: only ReverbStorage live controls; duration/decay
// change the prepared impulse shape and stay unmapped.
window.AionMidiReverbParameters=['volume','mix','damp','predelay','duration','decay'];
const previousSliderTargetTwo=window.AionMidiSliderTarget;
window.AionMidiSliderTarget=id=>{const reverb=window.AionMidiReverbParameters.findIndex(p=>id==='reverb'+p[0].toUpperCase()+p.slice(1));return reverb>=0?153+reverb:previousSliderTargetTwo(id);};
// Machine mode maps the six panel positions to 153..158 in plate order; the
// convolution names above remain the stable IDs when the engine is convolution.
const previousSliderTargetThree=window.AionMidiSliderTarget;
window.AionMidiSliderTarget=id=>{
 if(window.AionReverbMachineEngine){const pos=['volume','mix','duration','decay','damp','predelay'].indexOf(id.startsWith('reverb')?id[6].toLowerCase()+id.slice(7):'');if(pos>=0)return 153+pos;}
 return previousSliderTargetThree(id);
};
window.AionMidiDuskParameters=['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];
const previousDuskTarget=window.AionMidiSliderTarget;
window.AionMidiSliderTarget=id=>{const p=window.AionMidiDuskParameters.findIndex(p=>id==='dusk'+p[0].toUpperCase()+p.slice(1));return p>=0?159+p:previousDuskTarget(id);};
window.AionMidiModulationParameters=[['zigZ',167,['rate','depth','phase']],['griz',170,['rate','wave','depth','bias','drive','vcfMode','makeup','slewLimit','mix']]];
const previousModulationTarget=window.AionMidiSliderTarget;
window.AionMidiSliderTarget=id=>{
 for(const [prefix,base,parameters]of window.AionMidiModulationParameters){const p=parameters.findIndex(p=>id===prefix+p[0].toUpperCase()+p.slice(1));if(p>=0)return base+p;}
 return previousModulationTarget(id);
};
// Native INPUT strip: the five existing controls share the mapping UI and the
// same right-click learn / Shift-right-click clear path as loop controls.
window.AionMidiInputParameters=[['native-input-trim',179],['native-input-fader',180],['native-input-pan',181],['native-input-mute',182],['native-input-solo',183]];
const previousInputTarget=window.AionMidiSliderTarget;
window.AionMidiSliderTarget=id=>{const input=window.AionMidiInputParameters.find(([element])=>id===element);return input?input[1]:previousInputTarget(id);};
window.AionMidiLearnTarget=id=>{const mute=/^live_mm_mute_l_(\d+)$/.exec(id);if(mute)return Number(mute[1])<20?73+Number(mute[1]):-1;const m=/^loop-action-(\d+)$/.exec(id);return m?(Number(m[1])<20?Number(m[1]):-1):window.AionMidiSliderTarget(id);};
// Original main MUTE has no ID; recognise its bound button in its owning card.
window.AionMidiMuteButton=row=>[...(row?.querySelectorAll?.('button')||[])].find(e=>e.dataset?.nativeControl==='true'&&['MUTE','UNM'].includes(e.textContent?.trim()))||null;
window.AionMidiMuteStatus=(midi,doc)=>{
    for(let i=0;i<20;++i){const target=73+i,b=midi.bindings[target]||0;
        for(const button of [window.AionMidiMuteButton(doc.getElementById(`loop-${i}`)),doc.getElementById(`live_mm_mute_l_${i}`)])if(button){
            button.style.outline=midi.learnTarget===target?'2px solid #ff0':'';
            button.title=`Right-click: learn MUTE Note/CC/PC; Shift+right-click: clear${b?` | ${['','NOTE','CC','PC'][b&3]} ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
    }
};
window.AionMidiInputStatus=(midi,doc)=>{
    for(const [id,target] of window.AionMidiInputParameters){
        const element=doc.getElementById(id);if(!element)continue;
        const binding=midi.bindings[target]||0;
        element.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
        const detail=binding?` | ${['','NOTE','CC','PC'][binding&3]} ${(binding>>2)&127}${binding>>9?' CH '+(binding>>9):' ANY'}`:'';
        element.title=`Right-click: learn MIDI ${target<182?'CC':'Note/CC/PC'}; Shift-right-click: clear${detail}`;
    }
};
// Header short-action surfaces share the primary binding; nested controls do not.
window.AionMidiElementTarget=element=>{
    const direct=window.AionMidiLearnTarget(element?.id||'');if(direct>=0)return direct;
    const button=element?.closest?.('button');
    if(button){
        if(button.disabled)return -1;
        const target=window.AionMidiLearnTarget(button.id||'');if(target>=0)return target;
        const row=button.closest?.('[id^="loop-"]'),match=/^loop-(\d+)$/.exec(row?.id||'');
        if(match&&Number(match[1])<20&&window.AionMidiMuteButton(row)===button)return 73+Number(match[1]);
    }
    if(element?.closest?.('button,input,select,label,textarea,a,canvas'))return -1;
    const header=element?.closest?.('.loop-header'),row=header?.closest('[id^="live-loop-"]')||header?.closest('[id^="loop-"]');
    const match=/^(?:live-)?loop-(\d+)$/.exec(row?.id||'');
    if(!match||Number(match[1])>=20||row.querySelector('.loop-header')!==header)return -1;
    const target=Number(match[1]),main=element.ownerDocument?.getElementById(`loop-action-${target}`);
    return main&&!main.disabled?target:-1;
};
// Focus alone must not hide hardware updates after right-click learning.
window.AionMidiSliderEdit=class {
    constructor(element,{events=window,active=()=>document.activeElement}={}){
        this.element=element;this.active=active;this.pointers=new Set();this.keys=new Set();
        const clear=()=>{this.pointers.clear();this.keys.clear();};
        const down=e=>{if(e.button===0&&e.isPrimary!==false)this.pointers.add(e.pointerId);};
        const release=e=>this.pointers.delete(e.pointerId);
        const keyDown=e=>{if(['ArrowLeft','ArrowRight','ArrowUp','ArrowDown','Home','End','PageUp','PageDown'].includes(e.code))this.keys.add(e.code);};
        const keyUp=e=>this.keys.delete(e.code);
        element.addEventListener('pointerdown',down);
        events.addEventListener('pointerup',release,true);events.addEventListener('pointercancel',release,true);
        element.addEventListener('lostpointercapture',release);
        element.addEventListener('keydown',keyDown);
        events.addEventListener('keyup',keyUp,true);
        events.addEventListener('blur',clear);element.addEventListener('blur',clear);
        this.destroy=()=>{
            clear();
            const remove=(target,type,handler,capture)=>{if(typeof target.removeEventListener==='function')target.removeEventListener(type,handler,capture);};
            remove(element,'pointerdown',down);
            remove(events,'pointerup',release,true);remove(events,'pointercancel',release,true);
            remove(element,'lostpointercapture',release);
            remove(element,'keydown',keyDown);
            remove(events,'keyup',keyUp,true);
            remove(events,'blur',clear);remove(element,'blur',clear);
        };
    }
    update(value,bound){if(!this.pointers.size&&!this.keys.size&&(this.active()!==this.element||bound))this.element.value=value;}
};
// Mapping fields learn on focus, cancel on blur and release focus after completion.
window.AionMidiFieldLearn=class {
    constructor({send,notify,active=()=>document.activeElement}){this.send=send;this.notify=notify;this.active=active;this.pending=null;}
    focus(target,element){
        const pending=this.pending={target,element,revision:null};
        return this.send({action:'learn',target}).then(reply=>{if(this.pending===pending)pending.revision=reply.revision;}).catch(error=>{
            if(this.pending===pending){this.pending=null;if(this.active()===element)element.blur();}this.notify(error.message);
        });
    }
    blur(target,element){
        if(this.pending?.target!==target||this.pending.element!==element)return;
        this.pending=null;this.send({action:'cancelLearn',target}).catch(error=>this.notify(error.message));
    }
    render(midi){
        const p=this.pending;if(!p||p.revision===null||midi.revision<p.revision||midi.learnTarget===p.target)return;
        this.pending=null;if(this.active()===p.element)p.element.blur();
    }
};
window.AionMidiSetup=({rpc,notify,setMode})=>{
    window.AionMidiMarkup();let current=null;const modeSync=new window.AionMidiMode();
    const button=document.getElementById('enableMidiBtn'),status=document.getElementById('midiStatus'),mappingStatus=document.getElementById('mapping-status');
    const learnChannel=document.createElement('select');learnChannel.id='native-midi-learn-channel';learnChannel.className='effect-preset-select';
    for(let channel=0;channel<=16;++channel){const option=document.createElement('option');option.value=String(channel);option.textContent=channel?'Channel '+channel:'Any channel';learnChannel.append(option);}
    const channelLabel=document.createElement('label');channelLabel.textContent='Next Learn: ';channelLabel.append(learnChannel);
    const send=async request=>{const reply=await rpc({operation:'midiConfig',...request,...(request.action==='learn'?{channel:Number(learnChannel.value)}:{})});if(!reply.ok)throw Error(reply.error);return reply;};
    const fieldLearn=new window.AionMidiFieldLearn({send,notify});
    const route=document.createElement('div');route.id='native-midi-routing';route.className='module-content';
    const hint=document.createElement('p');hint.textContent='Click or Tab into a MIDI field, then send a Note, CC or Program Change. Leaving the field cancels learning. Right-click a loop main action button, main header/state text or LIVE loop header to learn; Shift+right-click clears its binding. Right-click a mapping field to clear; Escape cancels. PC = one tap; CC = rising edge. Only held notes can cut/delete (600 ms / 4 s).';
    const manual={en:['Native MIDI looper controls','Use INPUT MAPPING & CONTROLS → MIDI. Click or Tab into a field and send a Note, CC or Program Change; leaving the field cancels learning. Right-click clears it and Escape cancels learning. Right-click a loop main action button, main header/state text or LIVE loop header to learn Note/CC/Program Change directly; Shift+right-click clears that same mapping. Right-click MUTE/UNM or LIVE M to learn an independent mute toggle; Shift+right-click clears it. Presses toggle once; releases never restore mute or delete audio. Save Mappings stores bindings in native app/plugin state. PC sends one tap; a CC must return to zero before its next positive edge. Only a NOTE held from STOP can delete after 4 s; PC/CC triggers never hold-delete. Route native inputs here in Standalone, or through your DAW in plugins. LOOP TRACKS and LIVE volume faders share the same CC binding. Right-click a loop volume or pan slider to learn an expression/fader CC (including zero); Shift+right-click clears it. Escape or 10 s cancels learning. Slider CC values are continuous and never trigger loop actions. Other expression targets, synth MIDI, clock sync and gamepad mapping are still being migrated.'],es:['Controles MIDI nativos del looper','Usa INPUT MAPPING & CONTROLS → MIDI. Haz clic o usa Tab para entrar en un campo y envía Note, CC o Program Change; salir del campo cancela el aprendizaje. Clic derecho borra y Escape cancela. Clic derecho en el botón principal, la cabecera/estado principal o la cabecera LIVE de un loop aprende Note/CC/Program Change; Mayús+clic derecho borra esa misma asignación. Clic derecho en MUTE/UNM o LIVE M aprende un mute independiente; Mayús+clic derecho borra. Cada pulsación conmuta una vez; soltar nunca restaura mute ni borra audio. Save Mappings guarda las asignaciones en el estado nativo. PC es una pulsación; un CC debe volver a cero antes del siguiente valor positivo. Solo una NOTE mantenida desde STOP borra después de 4 s; PC/CC nunca borran por mantener. Selecciona entradas aquí en Standalone o en tu DAW para plugins. Los volúmenes de LOOP TRACKS y LIVE comparten la misma asignación CC. Clic derecho en volumen o panorama de un loop aprende CC continuo; Mayús+clic derecho borra. Escape o 10 s cancela. Otros parámetros, sintetizador MIDI, reloj y gamepad siguen en migración.'],pt:['Controlos MIDI nativos do looper','Usa INPUT MAPPING & CONTROLS → MIDI. Clica ou usa Tab para entrar num campo e envia Note, CC ou Program Change; sair do campo cancela a aprendizagem. Botão direito limpa e Escape cancela. Botão direito no botão principal, cabeçalho/estado principal ou cabeçalho LIVE de um loop aprende Note/CC/Program Change; Shift+botão direito limpa essa mesma atribuição. Botão direito em MUTE/UNM ou LIVE M aprende mute independente; Shift+botão direito limpa. Cada pressão alterna uma vez; largar nunca restaura mute nem apaga áudio. Save Mappings guarda as atribuições no estado nativo. PC é um toque; um CC tem de voltar a zero antes do próximo valor positivo. Só uma NOTE mantida desde STOP apaga após 4 s; PC/CC nunca apagam por manter. Escolhe entradas aqui em Standalone ou na DAW para plugins. Os volumes de LOOP TRACKS e LIVE partilham a mesma atribuição CC. Botão direito no volume ou panorama de um loop aprende CC contínuo; Shift+botão direito limpa. Escape ou 10 s cancela. Outros parâmetros, sintetizador MIDI, relógio e gamepad continuam em migração.']};
    for(const [language,[title,text]] of Object.entries(manual)){const panel=document.getElementById('manual-'+language);if(panel){const note=document.createElement('section');note.className='native-midi-manual';const heading=document.createElement('h4'),paragraph=document.createElement('p');heading.textContent=title;paragraph.textContent=text;note.append(heading,paragraph);panel.prepend(note);}}
    const refresh=document.createElement('button');refresh.className='std-btn small';refresh.textContent='REFRESH MIDI INPUTS';refresh.disabled=false;
    const channelsHelp=document.createElement('p');channelsHelp.textContent='Enable several inputs below. For overlapping controls, set your controllers to different MIDI channels and select that channel before Learn. This selector affects the next Learn only; saved mappings keep their channel. Devices sending identical messages on the same channel are not distinguished.';
    const devices=document.createElement('div');devices.id='native-midi-devices';route.append(hint,channelLabel,channelsHelp,refresh,devices);document.getElementById('keyMappingUI').append(route);
    const listDevices=async()=>{try{const reply=await rpc({operation:'midiDevices'});if(!reply.ok)throw Error(reply.error);devices.replaceChildren();
        if(!reply.standalone){devices.textContent='Plugin: route controller MIDI through the host.';return;}
        if(!reply.devices.length){devices.textContent='No native MIDI inputs found. Connect the controller and refresh.';return;}
        for(const device of reply.devices){const label=document.createElement('label'),check=document.createElement('input');check.type='checkbox';check.checked=device.enabled;check.disabled=false;label.append(check,document.createTextNode(' '+device.name+' '));devices.append(label);
            check.addEventListener('change',async()=>{try{const r=await rpc({operation:'setMidiDevice',id:device.id,enabled:check.checked});if(!r.ok)throw Error(r.error);}catch(e){notify(e.message);}await listDevices();});}
    }catch(e){notify(e.message);}};
    refresh.addEventListener('click',listDevices);
    document.getElementById('keyMappingUI').addEventListener('keydown',event=>{if((event.key==='Enter'||event.key===' '||event.code==='Space')&&event.target?.closest?.('.tab-btn'))event.stopPropagation();});
    const tabs=[...document.querySelectorAll('#keyMappingUI .tab-btn')];for(const tab of tabs){tab.disabled=tab.dataset.tab==='gamepad';if(!tab.disabled)tab.addEventListener('click',()=>{for(const t of tabs)t.classList.toggle('active',t===tab);for(const panel of document.querySelectorAll('#keyMappingUI .tab-content'))panel.classList.toggle('active',panel.id==='tab-'+tab.dataset.tab);});}
    tabs.find(t=>t.dataset.tab==='midi').click();
    for(let i=0;i<33;++i){const input=document.getElementById('map-midi-'+i);if(!input)continue;input.disabled=i>=20&&i<30;if(input.disabled)continue;input.title='Learn Note / CC / Program Change; right-click clears';
        input.addEventListener('focus',()=>{fieldLearn.focus(i,input).then(listDevices);});
        input.addEventListener('pointerdown',e=>{if(e.button===0&&document.activeElement===input)fieldLearn.focus(i,input).then(listDevices);});
        input.addEventListener('blur',()=>fieldLearn.blur(i,input));
        input.addEventListener('contextmenu',e=>{e.preventDefault();send({action:'clear',target:i}).catch(e=>notify(e.message));});
    }
    const save=document.getElementById('saveMappingsBtn');save.disabled=false;save.addEventListener('click',()=>send({action:'save'}).catch(e=>notify(e.message)));
    button.disabled=false;button.addEventListener('click',()=>send({action:'toggle'}).then(listDevices).catch(e=>notify(e.message)));
    document.addEventListener('keydown',e=>{if(e.code==='Escape'){if(current?.learnTarget>=0)e.preventDefault();send({action:'cancelLearn'}).catch(e=>notify(e.message));}},true);
    document.addEventListener('contextmenu',e=>{const target=window.AionMidiElementTarget(e.target);if(target<0||e.target.disabled)return;
        e.preventDefault();send({action:e.shiftKey?'clear':'learn',target}).then(listDevices).catch(error=>notify(error.message));});
    const kbd=['1','2','3','4','5','6','7','8','9','0'];for(let i=0;i<20;++i){const input=document.getElementById('map-kbd-'+i);if(input)input.value=i<10?kbd[i]:'Shift+'+kbd[i-10];}
    listDevices();
    return {mode:value=>{const sequence=modeSync.begin();return send({action:'mode',mode:value}).then(reply=>modeSync.ack(sequence,reply.revision)).catch(e=>{modeSync.fail(sequence);notify(e.message);});},sus:()=>send({action:'sus'}).catch(e=>notify(e.message)),render:midi=>{
        if(!midi)return;current=midi;fieldLearn.render(midi);
        const next=modeSync.observe(midi);if(next!==null)setMode(next);
        button.textContent=midi.enabled?'Disable Midi':'Enable Midi';
        document.getElementById('susModeIndicator').style.display=midi.sustain?'':'none';
        status.textContent=`${midi.enabled?'Native MIDI enabled':'Native MIDI disabled'} | ${midi.messages} messages | ${midi.actions} actions${midi.overflows?' | input overflow: held actions cancelled':''}${midi.rejected?' | rejected actions: '+midi.rejected:''}`;
        mappingStatus.textContent=midi.status||'';
        for(let i=0;i<20;++i)for(const [kind,base] of [['vol',33],['pan',53]]){
            const target=base+i,b=midi.bindings[target]||0;
            for(const id of [`loop-${kind}-slider-${i}`,...(kind==='vol'?[`live_mm_slider_l_${i}`]:[])]){
                const slider=document.getElementById(id);if(!slider)continue;
                slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
                slider.title=`Right-click: learn MIDI CC; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
            }
        }
        for(let i=0;i<33;++i){const input=document.getElementById('map-midi-'+i);if(!input)continue;const b=midi.bindings[i]||0;input.value=b?`${['','NOTE','CC','PC'][b&3]} ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:'';input.style.outline=midi.learnTarget===i?'2px solid #ff0':'';const trigger=i<20?document.getElementById(`loop-action-${i}`):null;if(trigger)trigger.style.outline=input.style.outline;const live=i<20?document.getElementById(`live-loop-${i}`)?.querySelector('.loop-header'):null;if(live)live.style.outline=input.style.outline;const header=i<20?document.getElementById(`loop-${i}`)?.querySelector('.loop-header'):null;if(header)header.style.outline=input.style.outline;}
        for(const [i,p]of window.AionMidiEqParameters.entries()){
            const slider=document.getElementById('eq'+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=93+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title=`Right-click: learn MIDI CC for selected EQ tab; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
        for(const [i,p]of window.AionMidiCompressorParameters.entries()){
            const slider=document.getElementById('compressor'+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=117+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title=`Right-click: learn MIDI CC for selected loop tab; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
        for(const [i,p]of window.AionMidiArpParameters.entries()){
            const slider=document.getElementById('arpDelay'+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=124+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title=`Right-click: learn MIDI CC for selected loop tab; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
        for(const [i,[effect,p]]of window.AionMidiDriveParameters.entries()){
            const slider=document.getElementById(effect+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=133+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title=`Right-click: learn MIDI CC for selected loop tab; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
        for(const [i,p]of window.AionMidiDelayParameters.entries()){
            const slider=document.getElementById('delay'+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=147+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title=`Right-click: learn MIDI CC for selected loop tab; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
        for(const [i,p] of window.AionMidiDuskParameters.entries()){
            const slider=document.getElementById('dusk'+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=159+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title='Right-click: learn MIDI CC for selected loop; Shift+right-click: clear'+(b?' | CC '+((b>>2)&127):'');
        }
        for(const [prefix,base,parameters]of window.AionMidiModulationParameters)for(const [i,p]of parameters.entries()){
            const slider=document.getElementById(prefix+p[0].toUpperCase()+p.slice(1));if(!slider)continue;
            const target=base+i,b=midi.bindings[target]||0;slider.style.outline=midi.learnTarget===target?'2px solid #f0f':'';
            slider.title=`Right-click: learn MIDI CC for selected loop; Shift+right-click: clear${b?` | CC ${(b>>2)&127}${b>>9?' CH '+(b>>9):' ANY'}`:''}`;
        }
        window.AionMidiMuteStatus(midi,document);
        window.AionMidiInputStatus(midi,document);
    }};
};})();
