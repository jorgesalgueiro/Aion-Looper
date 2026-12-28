// Native controls for the preserved ASCII interface. Audio stays in C++.
(() => {
    'use strict';
    document.addEventListener('DOMContentLoaded', () => {
        const rpc = window.AionNative?.request;
        if (!rpc || !window.AionLoopMarkup || !document.getElementById('inputTracksContainer')) return;
        let alive = true, mode = 'normal', snapshot = null, pending = null, busy = false;
        let lastFrame = -1, advancedAt = 0, pollTimer, error = '';
        let markerKey='';window.addEventListener('resize',()=>markerKey='');
        const rows = [], liveRows = [], liveMixerRows = [], input = document.getElementById('inputTracksContainer');
        let liveMasterRow=null,liveInputRow=null;
        const liveDroneRows=new Map(),liveSamplerRows=new Map(),liveDroneStrips=new Map(),liveSamplerStrips=new Map();
        let liveMixerBuilt=false,liveMixerInventoryKey='';
        // The only new area is native input configuration, inside the original INPUT MIXER.
        input.innerHTML = `<div class="mixer-row input-track-row" style="display:block">
            <div class="mixer-label">INPUT 0</div>
            <div style="display:flex; flex-wrap:wrap; gap:5px; align-items:center;">
                <label>SOURCE <select id="native-input-source" aria-label="Input source mode"><option value="stereo">STEREO</option><option value="mono-left">MONO L</option><option value="mono-right">MONO R</option></select></label>
                <label>LOOP CAPTURE <select id="native-input-loop-tap" aria-label="Armed-loop input capture tap (WET includes input trim/FX; DRY is unprinted input)"><option value="wet">WET</option><option value="dry">DRY</option></select></label>
                <label>TRIM <input id="native-input-trim" class="mixer-slider" type="range" min="0" max="2" step="0.01" value="1" aria-label="Input trim"><output id="native-input-trim-value">1.00</output></label>
                <label>FADER <input id="native-input-fader" class="mixer-slider" type="range" min="0" max="2" step="0.01" value="1" aria-label="Input fader"><output id="native-input-fader-value">1.00</output></label>
                <label>PAN <input id="native-input-pan" class="mixer-slider" type="range" min="0" max="10" step="0.5" value="5" aria-label="Input pan"><output id="native-input-pan-value">5.0</output></label>
                <button id="native-input-mute" type="button" class="small" aria-pressed="false">MUTE</button>
                <button id="native-input-solo" type="button" class="small" aria-pressed="false">SOLO</button>
                <label><input id="native-monitor" type="checkbox"> MONITOR</label>
                <label>MON LEVEL <input id="native-monitor-level" class="mixer-slider" type="range" min="0" max="2" step="0.01" value="1" aria-label="Monitor level"><output id="native-monitor-level-value">1.00</output></label>
            </div>
            <p id="native-input-meter" role="meter" aria-label="Input meter post-FX/fader/pan pre-mute/solo" style="font-size:11px;color:#0ff;">INPUT METER | -inf dBFS</p>
            <p id="native-input-capture-indicator" role="status" aria-live="polite" style="font-size:11px;color:#ff0;" hidden></p>
            <p id="native-input-capture-warning" role="alert" style="font-size:12px;color:#ff0;font-weight:bold;" hidden></p>
            <p>Standalone: choose device/ASIO driver and buffer in Options, then Unmute Input. Plugins use the host's audio routing.</p>
            <p id="native-status" role="status">Waiting for audio...</p>
            <p>Use LOAD on an empty loop to import a mono/stereo 16- or 24-bit PCM or 32-bit IEEE float WAV. Same-rate float samples are kept exactly. Offline band-limited conversion is supported only between 44.1 and 48 kHz; other mismatched rates are rejected. Float input must be finite and within +/-16.0; larger or nonfinite values reject the whole file. Conversion filters samples without clipping or normalization. Click a recorded loop waveform to export PCM16 WAV; Shift+click exports 32-bit float WAV. SAVE PROJ writes a versioned .aionp archive; LOAD PROJ restores it into an empty idle session, or replaces an idle stopped session after an explicit confirmation, at the exact same engine sample rate. Changing sample rate clears session audio and names.</p></div>`;
        // Input FX editing lives in the Effects Controls input tab, never inline
        // with the INPUT mixer/router strip. The panel stays hidden until the
        // matching actual input tab is selected.
        const inputFxStyle=document.createElement('style');
        inputFxStyle.textContent=`.input-fx-strip{display:flex;flex-wrap:wrap;align-items:center;gap:6px;margin-top:8px;padding-top:6px;border-top:1px dashed var(--term-dim,#444);font-size:10px}
.input-fx-strip .loop-track-fx-group{display:flex;flex-wrap:wrap;align-items:center;gap:5px}
.input-fx-strip input[type=text]{width:120px;font-family:monospace;text-transform:uppercase}
.input-fx-scope-chain-preset{display:flex;align-items:center;gap:4px;font-size:10px;margin:0 0 6px}
.input-fx-scope-chain-preset select{font-family:monospace}
.input-fx-links{display:flex;flex-wrap:wrap;gap:5px;margin-top:2px;flex-basis:100%}
.input-fx-link{white-space:nowrap}
.input-fx-active-count{font-size:10px;color:#888;white-space:nowrap}
.input-fx-active-count[data-enabled="true"]{color:#0f0}
button.input-fx-active-count{background:transparent;border:0;padding:0;font-family:inherit;cursor:pointer;text-decoration:underline dotted}
button.input-fx-active-count:focus-visible{outline:1px solid currentColor;outline-offset:2px}
.input-fx-strip .effect-link{padding:0 2px;background:transparent;border:0;text-decoration:underline;color:inherit;cursor:pointer;font:inherit}
.input-fx-panels{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,320px),1fr));gap:10px;align-items:start}
.input-fx-placement{min-width:0;margin:0;border:1px solid var(--term-dim,#333);padding:6px}
.input-fx-placement-header{display:flex;justify-content:space-between;align-items:center;gap:6px;font-size:10px;color:var(--term-cyan,#0ff);margin-bottom:4px}
.input-fx-placement-state{font-size:10px;color:#888}
.input-fx-placement-state[data-enabled="true"]{color:#0f0}
.input-fx-placement .retro-module{margin:0;border:0;padding:0}
.input-fx-placement[data-effect="eq"]{grid-column:1 / -1}
.input-fx-empty{font-size:11px;color:#888;margin:4px 0}
.input-fx-library{margin-top:12px;padding:8px;border-top:1px dashed var(--term-dim,#444)}
.input-fx-library-controls{display:flex;flex-wrap:wrap;align-items:center;gap:8px;margin-top:8px;font-size:10px}
`;
        document.head.append(inputFxStyle);
        // Input FX editing lives in the Effects Controls input tab, never inline
        // with the INPUT mixer/router strip. The panel stays hidden until the
        // matching actual input tab is selected; its effect panels are the same
        // regular effect components reused by loop tracks through target adapters.
        // Advertised input FX letters/help/title come from the shared regular
        // catalog so a newly supported effect cannot be silently omitted from
        // the input tab or chain field. Reverse stays loop-only (not catalogued).
        const inputFxSharedCatalog=window.AionEffectCatalog;
        const inputFxSharedLetters=inputFxSharedCatalog.map(effect=>effect.letter);
        const inputFxSharedHelp=inputFxSharedCatalog.map(effect=>`${effect.letter} (${effect.name})`).join(', ');
        const inputFxSharedChainExample=inputFxSharedLetters.slice(0,4).join('');
        const inputFxPanel=document.createElement('div');
        inputFxPanel.id='native-input-fx-panel';
        inputFxPanel.className='retro-module';
        inputFxPanel.dataset.fxScope='input';
        inputFxPanel.dataset.inputId='0';
        inputFxPanel.style.cssText='grid-column:1 / -1;display:none;border-color:#4fd';
        inputFxPanel.innerHTML=`<div class="module-header" style="color:#4fd"><span id="native-input-fx-title">INPUT 0 — EFFECTS CONTROLS</span><span style="font-size:10px"></span><button type="button" id="native-input-fx-scope-active-count" class="input-fx-active-count" aria-label="Input 0 FX scope active placements"></button></div>
            <div class="module-content">
            <div class="mixer-label"></div>
            <label class="input-fx-scope-chain-preset">CHAIN PRESET <select id="native-input-fx-scope-chain-preset" aria-label="Input 0 FX scope chain preset" title="Load chain order only; keep current effect settings"><option value="">CHAIN PRESET</option></select></label>
            <div id="native-input-fx-panels" class="input-fx-panels"></div>
            <details class="input-fx-library" open>
                <summary>GLOBAL/FULL PRESET LIBRARY</summary>
                <div class="input-fx-library-controls">
                    <label>NAME <input id="native-input-fx-preset-name" type="text" maxlength="64" aria-label="Input FX preset name"></label>
                    <button id="native-input-fx-preset-save" type="button" class="small">SAVE PRESET</button>
                    <button id="native-input-fx-preset-rename" type="button" class="small">RENAME PRESET</button>
                    <button id="native-input-fx-preset-duplicate" type="button" class="small">DUPLICATE PRESET</button>
                    <button id="native-input-fx-preset-move-up" type="button" class="small">MOVE UP</button>
                    <button id="native-input-fx-preset-move-down" type="button" class="small">MOVE DOWN</button>
                    <button id="native-input-fx-preset-delete" type="button" class="small">DELETE PRESET</button>
                </div>
            </details>
            <p style="font-size:11px;color:#888;margin-top:6px;">This tab edits INPUT 0 (InputId 0) FX only, after trim on the WET path, using the same regular panels, EQ graph/band editing/controls/presets and FULL/CHAIN preset semantics as loop tracks. Input FX supports up to four placements from ${inputFxSharedHelp}; loop-only effects and Reverse stay in the Loop tabs and factory chain presets that need unsupported letters or more than four placements are rejected by native without truncation. FULL PRESET loads the complete input FX state; CHAIN PRESET loads order only and keeps matching placement settings.</p>
            </div>`;
        document.getElementById('fx-controls-container').append(inputFxPanel);
        const inputFxStrip=document.createElement('div');
        inputFxStrip.className='input-fx-strip loop-track-fx-toolbar';
        inputFxStrip.innerHTML=`<div class="loop-track-fx-group"><button type="button" class="small" id="native-input-fx-open" data-input-fx-open title="Go to FX Controls">FX</button><select id="native-input-fx-preset" aria-label="Load Complete Input FX Preset" title="Load Complete Input FX Preset"><option value="">FULL PRESET</option></select><select id="native-input-chain-preset" aria-label="Apply Input FX Preset" title="Load chain order only; keep current effect settings"><option value="">CHAIN PRESET</option></select><input id="native-input-fx-chain" type="text" maxlength="256" aria-label="Input FX Chain" placeholder="${inputFxSharedChainExample}" title="${inputFxChainTitle(window.AionEffectCatalog)}"><a id="native-input-fx-mixin-link" href="#mod-sync" class="mixin-link" aria-label="Input FX mixin time">mixin time: 2s</a></div><span id="native-input-fx-links" class="input-fx-links loop-track-fx-group" role="group" aria-label="Input 0 effect toggles"></span>`;
        input.querySelector('.input-track-row > div:nth-child(2)')?.insertAdjacentElement('afterend',inputFxStrip);
        const output = document.createElement('div'); output.className='mixer-row';
        output.innerHTML=`<label for="native-master" class="mixer-label">VOLUME</label>
            <input id="native-master" class="mixer-slider" type="range" min="0" max="2" step="0.01" value="0.5" aria-label="Master output volume">
            <output id="native-master-value">0.50</output>`;
        document.querySelector('#mod-master .module-content').append(output);
        // Explicit performed-master recording reuses the original project/menu
        // button and elapsed-time display. One press starts immediately into
        // unique native local take storage with no destination picker; the next
        // press stops and finalizes. Destination choice is deferred to explicit
        // native save/export. Never inject duplicate recording UI into VU.
        const masterRecBtn=document.getElementById('masterRecBtn');
        const masterRecTimeDisplay=document.getElementById('masterRecTimeDisplay');
        const exportMasterBtn=document.getElementById('exportMasterBtn');
        const exportInputBtn=document.getElementById('exportInputBtn');
        const exportAllBtn=document.getElementById('exportAllBtn');
        const masterHeader=document.querySelector('#mod-master .module-header span:first-child');
        const masterLabel=masterHeader?.textContent??'MASTER OUTPUT';
        // Capture original semantic selectors before stripping inline browser audio handlers.
        const stopAll=document.querySelector('#mod-menu [onclick="stopAll()"]'); stopAll.id='native-stop-all';
        const clearAll=document.querySelector('#mod-menu [onclick="clearAll()"]');
        // Remove legacy handlers before enabling any control; original source files remain intact.
        const stripHandlers = element => {
            for (const node of [element, ...element.querySelectorAll('*')]) {
                for (const attribute of [...node.attributes]) if (/^on/i.test(attribute.name)) node.removeAttribute(attribute.name);
            }
        };
        stripHandlers(document.documentElement);
        document.getElementById('startOverlay')?.remove();
        // User-supplied marquee; keep the original reference assets intact.
        const logo = document.querySelector('#header pre .rainbow-text');
        if (logo) logo.textContent = `\n  
               ███                                                               ████
              ████                      ██      ███                 █           ██████                ███████                ████████                   ████           ██████████████         █████████████████         █████████
             ██████            █████████      ██████            █████          ██                   ██████████            ██████████████        ███       ████          █████████████████  ███████████████████        ████████████████
           ██  ████           ████████      ███ █████       █████████         ██                   ████   ███           ██████████████████    ██        ███████       ██████          ████        ███                 █████       ███
          ██   █████             ████      ███   ████     ███   ██████       ██                    ███                ████████     ████████ ███             ████   ████ ████           ███       ████               ██████      ███
         ██      ███   ██████   ████       ██     ██████ ███    ███████     ██                     ██                 ██████          ████████               ████  █    ████         ███         ███████████           ███ █████
        █        ███████████    ███       ███     ██████        ██ █████   ███                     ██                █████             ██████                 ████      ███     █████           ███████████            ██████
      ██   ██████████            ██       ██      █████        ██   █████  ███                    ███                █████              ██████                ████       ███████                 ███                   ███████
   ████████      ████           ███      ██      ██████        ███   ████████                     ███                █████               █████                ████      ██                      ███                   ██  ████
 ██████          ████           ███      ██       ███          ██      ██████                    ███                 █████               ██████              ████       ██                      ██                    ██  ██████
   ██            ████           ███      ██      ██           ███       █████                    ███                 █████               ███████            █████       ██                      ██           ██      ██     █████
████             █████          ██████    █    ███            ██         █████              ██   ██           █████   █████            ███████████        ██████       ██                      ███         █████     ██         ██████
███               ████      ████████      ██████            ████          ████            ████████████████ ██████      ███████       █████   ██████████████████        ██                ████████████ ██████████     ██           █████
██                ██       ████                             ███           ███              ███████████████████          █████████████████      ██████████████         ███                ███████████████████        ███
                                                                                                                           ████████████            ██████            ██                      ███                   ███
                                                                                                                                                                 █████                      ███                  ████
                                                                                                                                                                 ███                                             ███
                                                                                                                                                                 \n`;
        // Align glyph columns, not each ragged row independently.
        if (logo) logo.style.textAlign = 'left';
        const fitLogo = () => {
            const pre = document.querySelector('#header pre');
            if (!pre) return;
            pre.style.zoom = '';
            const width = Math.min(window.innerWidth, document.documentElement.clientWidth) - 80;
            if (pre.scrollWidth > width) pre.style.zoom = width / pre.scrollWidth;
        };
        fitLogo(); window.addEventListener('resize', fitLogo);
        const sticky = document.querySelector('.sticky-top');
        const fitScrollTargets = () => {
            const margin = `${Math.ceil(sticky?.getBoundingClientRect().height || 0) + 12}px`;
            document.getElementById('loopContainer').style.scrollMarginTop = margin;
            document.getElementById('ws-loops').style.scrollMarginTop = margin;
        };
        const stickyObserver = new ResizeObserver(fitScrollTargets);
        if (sticky) stickyObserver.observe(sticky);
        fitScrollTargets();
        document.querySelectorAll('button,input,select,textarea').forEach(e => {e.disabled=true; e.title='Unavailable in this preview';});
        const status = input.querySelector('#native-status');
        const master = output.querySelector('#native-master'), monitor = input.querySelector('#native-monitor');
        const inputSource=input.querySelector('#native-input-source'),inputLoopTap=input.querySelector('#native-input-loop-tap'),inputTrim=input.querySelector('#native-input-trim');
        const inputTrimValue=input.querySelector('#native-input-trim-value'),inputFader=input.querySelector('#native-input-fader');
        const inputFaderValue=input.querySelector('#native-input-fader-value'),inputPan=input.querySelector('#native-input-pan');
        const inputFxChain=inputFxStrip.querySelector('#native-input-fx-chain'),inputFxChainPreset=inputFxStrip.querySelector('#native-input-chain-preset');
        const inputFxLinks=inputFxStrip.querySelector('#native-input-fx-links'),inputFxOpen=inputFxStrip.querySelector('[data-input-fx-open]'),inputFxPanels=inputFxPanel.querySelector('#native-input-fx-panels');
        const inputFxMixinLink=inputFxStrip.querySelector('#native-input-fx-mixin-link'),fxMixTimeSel=document.getElementById('fxMixTimeSel');
        const inputFxPresetSelect=inputFxStrip.querySelector('#native-input-fx-preset'),inputFxPresetName=inputFxPanel.querySelector('#native-input-fx-preset-name');
        const inputFxPresetSave=inputFxPanel.querySelector('#native-input-fx-preset-save'),inputFxPresetDelete=inputFxPanel.querySelector('#native-input-fx-preset-delete');
        const inputFxPresetRename=inputFxPanel.querySelector('#native-input-fx-preset-rename'),inputFxPresetDuplicate=inputFxPanel.querySelector('#native-input-fx-preset-duplicate');
        const inputFxPresetMoveUp=inputFxPanel.querySelector('#native-input-fx-preset-move-up'),inputFxPresetMoveDown=inputFxPanel.querySelector('#native-input-fx-preset-move-down');
        const inputFxScopeActiveCount=inputFxPanel.querySelector('#native-input-fx-scope-active-count');
        const inputFxScopeChainPreset=inputFxPanel.querySelector('#native-input-fx-scope-chain-preset');
        const inputPanValue=input.querySelector('#native-input-pan-value'),inputMute=input.querySelector('#native-input-mute');
        const inputSolo=input.querySelector('#native-input-solo'),monitorLevel=input.querySelector('#native-monitor-level');
        // Learned INPUT-strip controls keep pointer/key drag ownership while a
        // MIDI CC arrives, matching the loop volume/pan adapters.
        const inputTrimMidi=new window.AionMidiSliderEdit(inputTrim),inputFaderMidi=new window.AionMidiSliderEdit(inputFader),inputPanMidi=new window.AionMidiSliderEdit(inputPan);
        const monitorLevelValue=input.querySelector('#native-monitor-level-value'),inputMeterLine=input.querySelector('#native-input-meter');
        const inputCaptureIndicator=input.querySelector('#native-input-capture-indicator'),inputCaptureWarning=input.querySelector('#native-input-capture-warning');
        const autoPlay = document.getElementById('autoPlayAfterRecord');
        const metroButton=document.getElementById('metronomeBtn'),metroVolume=document.getElementById('metronomeVol'),metroLabel=metroButton.textContent.trim();
        const globalUndo=document.getElementById('btnGlobalUndo'),globalRedo=document.getElementById('btnGlobalRedo');
        const enable = element => {element.disabled=false;element.title=element.getAttribute('aria-label')||element.textContent.trim();};
        [master,monitor,inputSource,inputLoopTap,inputTrim,inputFader,inputPan,inputMute,inputSolo,monitorLevel,autoPlay,metroButton,metroVolume,masterRecBtn,inputFxChain,inputFxChainPreset,inputFxScopeChainPreset,inputFxOpen,inputFxScopeActiveCount,inputFxPresetSelect,inputFxPresetName,inputFxPresetSave,inputFxPresetRename,inputFxPresetDuplicate,inputFxPresetMoveUp,inputFxPresetMoveDown,inputFxPresetDelete].forEach(enable);
        // INPUT_FX_PRESET_UI_BEGIN
        let inputFxPresetSelection='',inputFxPresetKey='',inputFxPresetLostFocus=null;
        function optionShown(value){
            return value===''||[...inputFxPresetSelect.children].some(option=>option.value===value);
        }
        function updatePresetButton(control,disabled){
            if(disabled&&document.activeElement===control)inputFxPresetLostFocus=control;
            control.disabled=disabled;
            if(!disabled&&inputFxPresetLostFocus===control){
                const active=document.activeElement;
                if(active===control||!active||active===document.body||active===document.documentElement){
                    if(active!==control&&typeof control.focus==='function')control.focus();
                }
                inputFxPresetLostFocus=null;
            }
        }
        function inputFxPresetIndex(value){
            return [...inputFxPresetSelect.children].findIndex(option=>option.value!==''&&option.value===value);
        }
        function showInputFxPresetSelection(){
            const shown=optionShown(inputFxPresetSelection);
            inputFxPresetSelect.value=shown?inputFxPresetSelection:'';
            const selected=inputFxPresetIndex(inputFxPresetSelection);
            const last=inputFxPresetSelect.children.length-1;
            updatePresetButton(inputFxPresetRename,inputFxPresetSelect.disabled||!inputFxPresetSelection||!shown);
            updatePresetButton(inputFxPresetDuplicate,inputFxPresetSelect.disabled||!inputFxPresetSelection||!shown);
            updatePresetButton(inputFxPresetMoveUp,inputFxPresetSelect.disabled||selected<0||selected<=1);
            updatePresetButton(inputFxPresetMoveDown,inputFxPresetSelect.disabled||selected<0||selected>=last);
            updatePresetButton(inputFxPresetDelete,inputFxPresetSelect.disabled||!inputFxPresetSelection||!shown);
        }
        function syncInputFxPresetOptions(presets,active){
            const list=Array.isArray(presets)?presets:[];
            const key=list.map(p=>`${Number(p.id)}:${String(p.name)}`).join('\n');
            if(key!==inputFxPresetKey){
                inputFxPresetKey=key;
                inputFxPresetSelect.replaceChildren();
                const custom=document.createElement('option');
                custom.value='';custom.textContent='FULL PRESET';inputFxPresetSelect.appendChild(custom);
                for(const preset of list){
                    const option=document.createElement('option');
                    option.value=String(preset.id);option.textContent=`[FULL] ${String(preset.name)}`;
                    inputFxPresetSelect.appendChild(option);
                }
                // Rebuild/removal is the only snapshot fact that retires a
                // selection. A stale poll before a just-saved option is displayed
                // must not discard the pending saved selection.
                if(inputFxPresetSelection&&!list.some(p=>String(p.id)===inputFxPresetSelection))
                    inputFxPresetSelection='';
            }
            const shown=optionShown(inputFxPresetSelection);
            inputFxPresetSelect.value=shown?inputFxPresetSelection:'';
            inputFxPresetSelect.disabled=!active;
            inputFxPresetSelect.title='Load Complete Input FX Preset';
            inputFxPresetName.disabled=!active;
            inputFxPresetSave.disabled=!active;
            const index=inputFxPresetIndex(shown?inputFxPresetSelection:'');
            const last=inputFxPresetSelect.children.length-1;
            updatePresetButton(inputFxPresetRename,!active||!inputFxPresetSelection||!shown);
            updatePresetButton(inputFxPresetDuplicate,!active||!inputFxPresetSelection||!shown);
            updatePresetButton(inputFxPresetMoveUp,!active||!shown||index<0||index<=1);
            updatePresetButton(inputFxPresetMoveDown,!active||!shown||index<0||index>=last);
            updatePresetButton(inputFxPresetDelete,!active||!inputFxPresetSelection||!shown);
        }
        inputFxPresetSelect.addEventListener('change',async()=>{
            const value=inputFxPresetSelect.value;
            if(!value){
                inputFxPresetSelection='';
                showInputFxPresetSelection();
                return;
            }
            const previous=inputFxPresetSelection;
            const reply=await sendMixer({presetId:Number(value)},false,'applyPreset');
            inputFxPresetSelection=reply?.ok?value:previous;
            showInputFxPresetSelection();
            refresh();
        });
        inputFxPresetSave.addEventListener('click',async()=>{
            const name=inputFxPresetName.value;
            if(!name.trim()){notify('Enter an input FX preset name');return;}
            const reply=await sendMixer({name},false,'savePreset');
            if(reply?.ok&&reply.preset){
                inputFxPresetSelection=String(reply.preset.id);
                inputFxPresetName.value='';
                showInputFxPresetSelection();
            }
            refresh();
        });
        inputFxPresetRename.addEventListener('click',async()=>{
            const value=inputFxPresetSelect.value;
            if(!value){notify('Select an input FX preset to rename');return;}
            const name=inputFxPresetName.value;
            if(!name.trim()){notify('Enter an input FX preset name');return;}
            const reply=await sendMixer({presetId:Number(value),name},false,'renamePreset');
            if(reply?.ok){
                inputFxPresetSelection=String(reply.preset?.id??value);
                inputFxPresetName.value='';
                showInputFxPresetSelection();
            }
            refresh();
        });
        inputFxPresetDuplicate.addEventListener('click',async()=>{
            const value=inputFxPresetSelect.value;
            if(!value){notify('Select an input FX preset to duplicate');return;}
            const name=inputFxPresetName.value;
            if(!name.trim()){notify('Enter an input FX preset name');return;}
            const reply=await sendMixer({presetId:Number(value),name},false,'duplicatePreset');
            if(reply?.ok&&reply.preset){
                inputFxPresetSelection=String(reply.preset.id);
                inputFxPresetName.value='';
                showInputFxPresetSelection();
            }
            refresh();
        });
        async function moveInputFxPreset(direction){
            const value=inputFxPresetSelect.value;
            const values=[...inputFxPresetSelect.children].map(option=>option.value).filter(value=>value!=='');
            const index=values.indexOf(value);
            if(!value||index<0){notify('Select an input FX preset to move');return;}
            const target=index+(direction==='up'?-1:1);
            if(target<0||target>=values.length){
                notify(direction==='up'?'Input FX preset is already first':'Input FX preset is already last');
                return;
            }
            const reply=await sendMixer({presetId:Number(value),direction},false,'movePreset');
            if(reply?.ok)inputFxPresetSelection=String(reply.preset?.id??value);
            showInputFxPresetSelection();
            refresh();
        }
        inputFxPresetMoveUp.addEventListener('click',()=>moveInputFxPreset('up'));
        inputFxPresetMoveDown.addEventListener('click',()=>moveInputFxPreset('down'));
        inputFxPresetDelete.addEventListener('click',async()=>{
            const value=inputFxPresetSelect.value;
            if(!value){notify('Select an input FX preset to delete');return;}
            const reply=await sendMixer({presetId:Number(value)},false,'deletePreset');
            if(reply?.ok)inputFxPresetSelection='';
            showInputFxPresetSelection();
            refresh();
        });
        // INPUT_FX_PRESET_UI_END
        const saveProjectButton=document.getElementById('btnSaveProj');
        const loadProjectButton=document.getElementById('btnLoadProj');
        const projectNameInput=document.getElementById('projectName');
        if(projectNameInput){
            enable(projectNameInput);
            projectNameInput.title='Project name saved in the .aionp manifest';
        }
        // The native owner is authoritative; local text stays intact until its own
        // accepted command and native revision are observed together. An input
        // event advances the edit identity so an older delayed acknowledgment can
        // never release a newer edit, and a successful reply stays pending while
        // an in-flight stale poll still carries the previous owner.
        // PROJECT_NAME_EDITOR_BEGIN
        const createProjectNameEditor=(input,status,readSnapshot,rpcCall,isActive)=>{
            let dirty=false,editSerial=0,accepted=null,observedRevision=null;
            // Highest successful native revision not yet seen in telemetry. It
            // fences snapshot equality independently of local edit identity, so a
            // success whose text edit is already obsolete still proves that the
            // pre-command snapshot is stale.
            let fencedRevision=null;
            // Dispatched edits remain unconfirmed until their own reply is known.
            // Snapshot value equality cannot stand in for that identity: while an
            // older command is in flight (or successful but unpolled) the snapshot
            // may still carry the pre-command owner, so reverting to it is a new
            // intent that must still be sent.
            const unsettled=new Set();
            const revisionOf=value=>typeof value==='number'&&Number.isFinite(value)?value:null;
            const staleFence=revision=>fencedRevision!==null
                &&(revision===null||fencedRevision>revision);
            const send=async(name,edit)=>{
                const current=readSnapshot();
                if(current&&name===(current.projectName??'')
                    &&unsettled.size===0&&!accepted
                    &&!staleFence(revisionOf(current.projectNameRevision))){
                    if(edit===editSerial)dirty=false;
                    return;
                }
                unsettled.add(edit);
                let replied=false;
                try{
                    const reply=await rpcCall({operation:'project',action:'name',projectName:name});
                    replied=true;
                    if(!reply.ok)throw Error(reply.error||'Project name was not changed');
                    // Record every successful native acceptance before ownership
                    // is considered: an obsolete local edit still advances the
                    // native revision past the snapshot this command read.
                    const revision=revisionOf(reply.projectNameRevision);
                    if(revision!==null&&(fencedRevision===null||revision>fencedRevision))
                        fencedRevision=revision;
                    if(edit===editSerial)
                        accepted={name,revision,edit};
                }finally{
                    // A transport throw leaves the command unsettled: it may
                    // still have reached the native owner, so later equality is
                    // untrusted until a newer command is dispatched.
                    if(replied)unsettled.delete(edit);
                }
            };
            if(input){
                input.addEventListener('input',()=>{dirty=true;++editSerial;});
                input.addEventListener('change',async()=>{
                    const name=input.value,edit=++editSerial;
                    try{
                        await send(name,edit);
                    }catch(e){
                        if(edit!==editSerial)return;
                        accepted=null;dirty=false;
                        input.value=readSnapshot()?.projectName??'';
                        status.textContent=String(e.message);
                    }
                });
            }
            // LOAD flushes pending typing before its session witness is captured.
            const flush=async()=>{
                if(!dirty||!input)return;
                const name=input.value,edit=++editSerial;
                await send(name,edit);
            };
            const sync=()=>{
                const current=readSnapshot();
                const nativeRevision=revisionOf(current?.projectNameRevision);
                // A poll started before a newer one is not allowed to move the
                // field; revisions are monotonic for this processor lifetime.
                if(nativeRevision!==null&&observedRevision!==null
                    &&nativeRevision<observedRevision)
                    return;
                if(nativeRevision!==null)observedRevision=nativeRevision;
                // A newer proven observation supersedes every acceptance it
                // covers, keeping the fence a single bounded value.
                if(nativeRevision!==null&&fencedRevision!==null
                    &&nativeRevision>=fencedRevision)
                    fencedRevision=null;
                if(input&&accepted){
                    const caughtUp=accepted.revision===null
                        ?(typeof current?.projectName==='string'&&current.projectName===accepted.name)
                        :(nativeRevision!==null&&nativeRevision>=accepted.revision);
                    if(caughtUp){
                        const pending=accepted;accepted=null;
                        if(editSerial===pending.edit)dirty=false;
                    }
                }
                if(!input)return;
                // Equality is not an acknowledgment while a dispatched edit is
                // still in flight, transport-unknown, successful but not yet
                // polled, or known to postdate this snapshot.
                if(dirty&&!accepted&&unsettled.size===0
                    &&!staleFence(nativeRevision)
                    &&typeof current?.projectName==='string'
                    &&current.projectName===input.value)
                    dirty=false;
                if(!dirty&&!accepted&&isActive&&!isActive()
                    &&typeof current?.projectName==='string'
                    &&input.value!==current.projectName)
                    input.value=current.projectName;
            };
            return {flush,sync,isDirty:()=>dirty};
        };
        // PROJECT_NAME_EDITOR_END
        const projectNameEditor=createProjectNameEditor(projectNameInput,status,()=>snapshot,
            request=>rpc(request),()=>document.activeElement===projectNameInput);
        if(saveProjectButton){enable(saveProjectButton);saveProjectButton.title='Save an inspectable .aionp project archive';}
        if(loadProjectButton){enable(loadProjectButton);loadProjectButton.title='Open a versioned .aionp project into an empty session or replace an idle stopped session';}
        // D2b35: one narrow ASCII-style convenience action beside LOAD PROJ. It
        // only targets the native owner's last SUCCESSFUL save/open; no picker,
        // automatic startup load or recent-files list is introduced.
        const reopenProjectButton=document.createElement('button');
        reopenProjectButton.id='btnReopenProj';
        reopenProjectButton.className='std-btn btn-orange';
        reopenProjectButton.textContent='REOPEN LAST';
        reopenProjectButton.disabled=true;
        reopenProjectButton.title='No recently saved or opened project is available';
        if(loadProjectButton&&loadProjectButton.parentElement)
            loadProjectButton.insertAdjacentElement('afterend',reopenProjectButton);
        // D2b35: a tiny adjacent FORGET action for a remembered archive that was
        // moved or deleted. It only clears the recent-project pointer; the
        // archive and every live loop remain untouched.
        const forgetRecentButton=document.createElement('button');
        forgetRecentButton.id='btnForgetRecentProj';
        forgetRecentButton.className='std-btn';
        forgetRecentButton.textContent='FORGET';
        forgetRecentButton.title='Forget the recent project pointer without deleting the archive or changing the session';
        forgetRecentButton.style.display='none';
        reopenProjectButton.insertAdjacentElement('afterend',forgetRecentButton);
        // D2b36: explicit crash recovery of the one fixed native autosave. It is
        // hidden unless a validated recovery archive exists; it never runs at
        // startup and never becomes a recent-project choice.
        const recoverProjectButton=document.createElement('button');
        recoverProjectButton.id='btnRecoverProj';
        recoverProjectButton.className='std-btn btn-green';
        recoverProjectButton.textContent='RECOVER AUTOSAVE';
        recoverProjectButton.disabled=true;
        recoverProjectButton.style.display='none';
        recoverProjectButton.title='No validated autosave recovery is available';
        forgetRecentButton.insertAdjacentElement('afterend',recoverProjectButton);
        // One native complete-performance export action. The chooser, admission
        // and every file writer stay in the production processor; this button
        // only orders the existing reaperExportPerformance request.
        const exportRppButton=document.createElement('button');
        exportRppButton.id='btnExportRpp';
        exportRppButton.className='std-btn btn-green';
        exportRppButton.textContent='EXPORT RPP';
        exportRppButton.disabled=true;
        exportRppButton.title='Export every committed stopped loop to a REAPER .rpp project plus relative WAV media';
        recoverProjectButton.insertAdjacentElement('afterend',exportRppButton);
        // D2b33: explicit in-page replacement confirmation. It names the chosen
        // archive, shows only while the native state is awaitingReplace, and its
        // CANCEL sends the ordinary project cancellation; nothing is cleared early.
        const projectOpenConfirm=document.createElement('div');
        projectOpenConfirm.id='native-project-replace-confirm';
        projectOpenConfirm.setAttribute('role','alertdialog');
        projectOpenConfirm.setAttribute('aria-live','assertive');
        projectOpenConfirm.style.cssText='display:none;margin-top:6px;padding:6px;border:1px solid #fa0;background:#1a1200;color:#ffb000;font-family:monospace;font-size:12px;line-height:1.4;';
        const projectOpenConfirmText=document.createElement('p');
        projectOpenConfirmText.id='native-project-replace-text';
        projectOpenConfirmText.style.margin='0 0 6px';
        const projectOpenConfirmButtons=document.createElement('div');
        const projectOpenReplaceButton=document.createElement('button');
        projectOpenReplaceButton.id='native-project-replace-accept';
        projectOpenReplaceButton.className='std-btn btn-red';
        projectOpenReplaceButton.textContent='REPLACE';
        projectOpenReplaceButton.title='Discard the current stopped session and open the chosen project';
        const projectOpenCancelButton=document.createElement('button');
        projectOpenCancelButton.id='native-project-replace-cancel';
        projectOpenCancelButton.className='std-btn btn-blue';
        projectOpenCancelButton.textContent='CANCEL';
        projectOpenCancelButton.title='Keep the current session';
        projectOpenConfirmButtons.append(projectOpenReplaceButton,projectOpenCancelButton);
        projectOpenConfirm.append(projectOpenConfirmText,projectOpenConfirmButtons);
        if(loadProjectButton){
            const actions=loadProjectButton.closest('.project-file-actions');
            (actions||loadProjectButton).insertAdjacentElement('afterend',projectOpenConfirm);
        }
        const toggleMetronome=async()=>{try{const reply=await rpc({operation:'toggleMetronome'});if(!reply.ok)throw Error(reply.error||'Metronome unavailable');}catch(e){notify(e.message);}};
        metroButton.addEventListener('click',toggleMetronome);
        metroVolume.addEventListener('input',()=>{document.getElementById('metroVolDisplay').textContent=Number(metroVolume.value).toFixed(2);setParameter('metronomeVolume',Number(metroVolume.value));});
        let pendingMainTabSwitch=null,lastLoopFxTabFocus=null;
        const mainTabIds=['ws-loops','ws-drone','ws-tracker','ws-live'];
        const workspaceScope=id=>id==='ws-live'?'live-loop':'loop';
        document.addEventListener('click',event=>{
            const button=event.target?.closest?.('.main-tab-btn');
            if(!button)return;
            const buttons=[...document.querySelectorAll('.main-tab-btn')];
            const targetId=mainTabIds[buttons.indexOf(button)];
            const sourceId=document.querySelector('.workspace-panel.active')?.id||'';
            if(!((sourceId==='ws-loops'||sourceId==='ws-live')&&(targetId==='ws-loops'||targetId==='ws-live')&&targetId!==sourceId)){
                if(sourceId!==targetId)lastLoopFxTabFocus=null;
                pendingMainTabSwitch=null;return;
            }
            const sourceScope=workspaceScope(sourceId),active=document.activeElement;
            const activeFocus=active&&typeof active.closest==='function'&&!active.closest('.main-tab-btn')?signalChain.focusDescriptor(active):null;
            const focus=(activeFocus&&activeFocus.scope===sourceScope?activeFocus:null)
                ||(active&&active.classList?.contains('main-tab-btn')&&lastLoopFxTabFocus&&lastLoopFxTabFocus.scope===sourceScope?lastLoopFxTabFocus:null);
            pendingMainTabSwitch={sourceId,targetId,focus:focus?{scope:focus.scope,track:focus.track,key:focus.key}:null,scrollX:window.scrollX,scrollY:window.scrollY};
        },true);
        const bindTabs=(buttonClass,panelClass,ids)=>{
            const buttons=[...document.querySelectorAll(buttonClass)];
            buttons.forEach((button,i)=>{enable(button);
                // Focused tabs activate natively without leaking Enter/Space to global STOP ALL.
                button.addEventListener('keydown',event=>{
                    if(event.key==='Enter'||event.key===' '||event.code==='Space')event.stopPropagation();
                });
                button.addEventListener('click',()=>{
                document.querySelectorAll(panelClass).forEach(p=>p.classList.remove('active'));
                buttons.forEach(b=>b.classList.remove('active'));
                document.getElementById(ids[i]).classList.add('active');button.classList.add('active');
                if(ids[i]==='ws-live'&&snapshot){createLiveRows(snapshot);refresh();}
                if(buttonClass==='.main-tab-btn'){
                    const pending=pendingMainTabSwitch;pendingMainTabSwitch=null;
                    if(pending&&pending.targetId===ids[i]){
                        const restored=pending.focus?signalChain.restoreTabFocus(pending.focus,workspaceScope(pending.targetId)):false;
                        if(pending.focus&&!restored)lastLoopFxTabFocus=null;
                        if(window.scrollX!==pending.scrollX||window.scrollY!==pending.scrollY)
                            window.scrollTo({left:pending.scrollX,top:pending.scrollY,behavior:'instant'});
                    }
                }
            });});
        };
        bindTabs('.main-tab-btn','.workspace-panel',['ws-loops','ws-drone','ws-tracker','ws-live']);
        bindTabs('.manual-tab-btn','.manual-content',['manual-en','manual-es','manual-pt']);
        // Native manual addendum; preserved reference assets remain byte-identical.
        const holdManual={
            en:['Delete a bad loop: hold STOP for 4 seconds','Press and continuously hold the main STOP button or assigned number key for 4 s to delete the loop and its Undo/Redo history. Releasing before 4 s keeps the audio. The four seconds start on the initial press, not when playback stops.','A quick tap stops playback or schedules its stop when sync is enabled. Holding for 600 ms cuts pending playback immediately, without deleting audio. Keep holding until 4 s to delete, in any sync mode. DEL cancels the track’s unsent actions and clears it, including while saving.','Only a press that starts on STOP or STOP NOW can hold-to-delete. Holding PLAY, FINISH, CANCEL or RECORD never deletes the resulting loop. Header/state-text clicks are short actions only. Releasing before 4 s, cancelling pointer capture, losing focus or STOP ALL cancels a pending deletion, even while it is queued. Clearing a track or changing audio configuration also cancels its old holds.'],
            es:['Borrar un loop: mantén STOP durante 4 segundos','Mantén pulsado continuamente el botón principal STOP o la tecla asignada durante 4 s para borrar el loop y su historial Undo/Redo. Soltar antes de 4 s conserva el audio. El tiempo empieza al pulsar, no al detenerse la reproducción.','Un toque breve detiene o programa la parada con sync. Mantener durante 600 ms corta inmediatamente la reproducción pendiente sin borrar audio. Sigue pulsando hasta 4 s para borrar, en cualquier modo sync. DEL cancela las acciones pendientes de esa pista y la borra, incluso mientras guarda.','Solo una pulsación iniciada en STOP o STOP NOW permite borrar al mantener. Mantener PLAY, FINISH, CANCEL o RECORD no borra el loop. La cabecera y el estado solo ejecutan la acción breve. Soltar antes de 4 s, cancelar la captura del puntero, perder el foco o STOP ALL cancela el borrado pendiente, incluso si espera en la cola. Borrar una pista o cambiar la configuración de audio también cancela sus pulsaciones antiguas.'],
            pt:['Apagar um loop: manter STOP durante 4 segundos','Mantém continuamente o botão principal STOP ou a tecla atribuída durante 4 s para apagar o loop e o histórico Undo/Redo. Soltar antes de 4 s mantém o áudio. O tempo conta desde que primes, não desde que a reprodução para.','Um toque breve para a reprodução ou agenda a paragem com sync. Manter durante 600 ms corta imediatamente a reprodução pendente sem apagar áudio. Continua a premir até 4 s para apagar, em qualquer modo sync. DEL cancela as ações pendentes dessa pista e apaga-a, mesmo durante a gravação dos dados.','Só uma pressão iniciada em STOP ou STOP NOW permite apagar ao manter. Manter PLAY, FINISH, CANCEL ou RECORD não apaga o loop. O cabeçalho e o estado só executam a ação breve. Soltar antes de 4 s, cancelar a captura do ponteiro, perder o foco ou STOP ALL cancela a eliminação pendente, mesmo em espera na fila. Apagar uma pista ou mudar a configuração de áudio também cancela as pressões antigas.']
        };
        holdManual.en.push('Metronome: use Metro[N]ome or N. Its VOLUME is independent of MASTER and its sound is excluded from internal loop recording. Static recording: SOUND plays a 100 ms triangle cue on each beat of the final bar, with a higher final cue. Cues bypass MASTER and stay out of internal loop recordings; CANCEL, DEL and STOP ALL silence pending cues. VISUAL and SOUND independently request the same lead-in. OFF and DYNAMIC start immediately.');
        holdManual.es.push('Metrónomo: usa Metro[N]ome o N. Su VOLUME es independiente de MASTER y su sonido no se incluye en la grabación interna de loops. En grabación STATIC, SOUND reproduce tonos de 100 ms en el último compás, con un tono final más agudo. No pasan por MASTER ni entran en los loops. CANCEL, DEL y STOP ALL cancelan los tonos pendientes. VISUAL y SOUND son independientes; OFF y DYNAMIC empiezan de inmediato.');
        holdManual.pt.push('Metrónomo: usa Metro[N]ome ou N. O seu VOLUME é independente de MASTER e o som não entra na gravação interna dos loops. Na gravação STATIC, SOUND toca sinais de 100 ms no último compasso, com o último sinal mais agudo. Não passam por MASTER nem entram nos loops. CANCEL, DEL e STOP ALL cancelam os sinais pendentes. VISUAL e SOUND são independentes; OFF e DYNAMIC começam de imediato.');
        holdManual.en.push('Start: drag the original slider to choose a playback phase; release applies it after 50 ms while playing. Dragging alone keeps the current source running. The recorded audio is preserved. STOP ALL keeps the chosen phase and cancels pending restarts; DEL resets it. Q snaps Start to the nearest sixteenth-note division of the recorded duration using the current BPM; during playback it applies after 50 ms. Clips shorter than half a sixteenth stay unchanged. The < and > buttons nudge Start by 1/64 note at the current BPM and apply after 50 ms while playing. Tiny clips wrap across multiple cycles safely; stopped loops stay stopped.');
        holdManual.es.push('Start: arrastra el deslizador para elegir la fase; al soltar se aplica tras 50 ms durante la reproducción. Mientras arrastras continúa la fuente actual. El audio grabado se conserva. STOP ALL conserva la fase y cancela los reinicios pendientes; DEL la restablece. Q ajusta Start a la división de semicorchea más cercana según la duración grabada y el BPM actual; durante la reproducción se aplica tras 50 ms. Los clips menores que media semicorchea no cambian. Los botones < y > ajustan Start en 1/64 de nota al BPM actual y se aplican tras 50 ms durante la reproducción. Los clips muy cortos se envuelven entre varios ciclos; los loops detenidos no empiezan.');
        holdManual.pt.push('Start: arrasta o controlo para escolher a fase; ao soltar aplica-se após 50 ms durante a reprodução. Enquanto arrastas, a fonte atual continua. O áudio gravado é preservado. STOP ALL mantém a fase e cancela os reinícios pendentes; DEL repõe a fase. Q ajusta Start à divisão de semicolcheia mais próxima usando a duração gravada e o BPM atual; durante a reprodução aplica-se após 50 ms. Clips menores que meia semicolcheia não mudam. Os botões < e > ajustam Start em 1/64 de nota ao BPM atual e aplicam-se após 50 ms durante a reprodução. Clips muito curtos dão a volta a vários ciclos em segurança; loops parados continuam parados.');
        holdManual.en.push('WAV: click a recorded loop waveform and choose the filename and folder in the native save dialog. An ordinary click exports the stored take at its capture sample rate in stereo PCM16; Shift+click exports format-3 32-bit IEEE float WAV, preserving finite sample values and headroom above 0 dBFS without clipping or normalization. Volume, pan, reverse, speed and STUT control playback; exporting reads the stored samples. Cancel keeps the loop. Closing or reloading the editor cancels an unchosen destination; a selected background write completes.');
        holdManual.es.push('WAV: haz clic en la forma de onda de un loop grabado y elige el nombre y la carpeta en el diálogo nativo. Un clic normal exporta la toma almacenada a su frecuencia de captura en PCM16 estéreo; Mayús+clic exporta WAV de coma flotante IEEE de 32 bits (formato 3), conservando las muestras finitas y el margen por encima de 0 dBFS sin recortar ni normalizar. Volumen, panorama, reverse, velocidad y STUT controlan la reproducción; la exportación lee las muestras almacenadas. Cancel conserva el loop. Cerrar o recargar el editor cancela un destino pendiente; una escritura ya elegida termina en segundo plano.');
        holdManual.pt.push('WAV: clica na forma de onda de um loop gravado e escolhe o nome e a pasta no diálogo nativo. Um clique normal exporta a tomada guardada à frequência de captura em PCM16 estéreo; Shift+clique exporta WAV de vírgula flutuante IEEE de 32 bits (formato 3), preservando as amostras finitas e a margem acima de 0 dBFS sem cortar nem normalizar. Volume, panorama, reverse, velocidade e STUT controlam a reprodução; a exportação lê as amostras guardadas. Cancel mantém o loop. Fechar ou recarregar o editor cancela um destino por escolher; uma escrita já escolhida termina em segundo plano.');
        holdManual.en.push('Project save and open: SAVE PROJ writes one versioned .aionp ZIP with the project name, native state and float32 WAVs for every stored loop, while playback may continue. The archive is inspectable and is saved atomically; a failed or cancelled save keeps the previous file. LOAD PROJ restores the saved sample rate, names, controls and settings into an empty idle session, or replaces a fully idle stopped session after an explicit confirmation naming the archive, at the exact same engine rate. Playing, queued, recording and finalizing loops are refused; CANCEL keeps the current session. A rejected or cancelled open leaves the previous session unchanged and never resamples.');
        holdManual.es.push('Guardar y abrir proyecto: SAVE PROJ escribe un ZIP .aionp versionado con el nombre del proyecto, el estado nativo y WAV float32 de cada loop guardado, mientras la reproducción puede continuar. El archivo es inspeccionable y se guarda de forma atómica; un guardado fallido o cancelado conserva el archivo anterior. LOAD PROJ restaura la frecuencia, nombres, controles y ajustes en una sesión vacía e inactiva, o reemplaza una sesión totalmente detenida e inactiva tras una confirmación explícita que nombra el archivo, a la misma frecuencia exacta del motor. Se rechazan loops en reproducción, en cola, grabando o finalizando; CANCEL conserva la sesión actual. Una apertura rechazada o cancelada deja la sesión anterior intacta y nunca remuestrea.');
        holdManual.pt.push('Guardar e abrir projeto: SAVE PROJ escreve um ZIP .aionp versionado com o nome do projeto, o estado nativo e WAV float32 de cada loop guardado, enquanto a reprodução pode continuar. O arquivo é inspecionável e é guardado atomicamente; um guardar falhado ou cancelado mantém o ficheiro anterior. LOAD PROJ restaura a frequência, nomes, controlos e definições numa sessão vazia e inativa, ou substitui uma sessão totalmente parada e inativa após uma confirmação explícita que nomeia o arquivo, à mesma frequência exata do motor. Reprodução, fila, gravação e finalização são recusadas; CANCEL mantém a sessão atual. Uma abertura rejeitada ou cancelada mantém a sessão anterior intacta e nunca reamostra.');
        holdManual.en.push('Autosave recovery: while you edit, Aion keeps one fixed recovery archive in its application-data folder, separate from recent projects. It never loads or replaces a session automatically, and REOPEN LAST never chooses it. When a validated archive exists, RECOVER AUTOSAVE appears beside the project buttons with its saved name and time. An empty idle session opens it directly; a nonempty fully stopped session asks you to confirm replacing the current session. Playing, queued, recording and finalizing loops are refused. CANCEL keeps the current session and the recovery archive; a confirmed recovery restores the take without adding the recovery file to recent projects.');
        holdManual.es.push('Recuperación automática: mientras editas, Aion mantiene un único archivo de recuperación fijo en la carpeta de datos de la aplicación, separado de los proyectos recientes. Nunca abre ni sustituye una sesión automáticamente, y REOPEN LAST nunca lo elige. Cuando existe un archivo validado, RECOVER AUTOSAVE aparece junto a los botones de proyecto con su nombre y hora guardados. Una sesión vacía e inactiva lo abre directamente; una sesión no vacía totalmente detenida pide confirmar la sustitución de la sesión actual. Se rechazan loops en reproducción, en cola, grabando o finalizando. CANCEL conserva la sesión actual y el archivo de recuperación; una recuperación confirmada restaura la toma sin añadir el archivo de recuperación a los proyectos recientes.');
        holdManual.pt.push('Recuperação automática: enquanto editas, o Aion mantém um único ficheiro de recuperação fixo na pasta de dados da aplicação, separado dos projetos recentes. Nunca abre nem substitui uma sessão automaticamente, e REOPEN LAST nunca o escolhe. Quando existe um ficheiro validado, RECOVER AUTOSAVE aparece junto aos botões de projeto com o nome e a hora guardados. Uma sessão vazia e inativa abre-o diretamente; uma sessão não vazia totalmente parada pede confirmação para substituir a sessão atual. Reprodução, fila, gravação e finalização são recusadas. CANCEL mantém a sessão atual e o ficheiro de recuperação; uma recuperação confirmada restaura a tomada sem adicionar o ficheiro de recuperação aos projetos recentes.');
        for(const [language,copy] of Object.entries(holdManual)){
            const note=document.createElement('div');note.id=`native-hold-manual-${language}`;
            for(const [index,text] of copy.entries()){const line=document.createElement(index?'p':'h4');line.textContent=text;note.append(line);}
            const panel=document.getElementById(`manual-${language}`);panel.insertBefore(note,panel.querySelector('h4'));
        }


        const syncModes=[...document.querySelectorAll('input[name=syncMode]')];
        const timingControls={syncBpm:document.getElementById('bpmInput'),syncBars:document.getElementById('numBars'),syncNum:document.getElementById('timeSigNum'),syncDen:document.getElementById('timeSigDen'),countInVisual:document.getElementById('countInVisual'),countInAudio:document.getElementById('countInAudio')};
        // Compact ASCII TAP next to the original BPM input. The running native
        // message owner timestamps taps itself; this button sends no wall/browser
        // time. First tap only arms, later taps use the shared tapTempo operation.
        const tapTempo=document.createElement('button');
        tapTempo.type='button';tapTempo.id='tapTempo';tapTempo.className='small';tapTempo.textContent='TAP';
        tapTempo.setAttribute('aria-label','Tap tempo');
        tapTempo.title='TAP tempo: first tap arms; tap 200–2000 ms apart to set 30–300 BPM. Over 3 s idle resets.';
        tapTempo.style.cssText='flex:0 0 auto;width:auto;min-width:46px;margin:0;padding:0 8px;font-size:10px';
        const bpmRow=document.createElement('div');
        bpmRow.style.cssText='display:flex;gap:4px;align-items:stretch;min-width:0';
        timingControls.syncBpm.before(bpmRow);bpmRow.append(timingControls.syncBpm,tapTempo);
        tapTempo.addEventListener('pointerdown',event=>event.stopPropagation());
        tapTempo.addEventListener('click',async event=>{
            event.preventDefault();event.stopPropagation();
            if(tapTempo.disabled)return;
            tapTempo.disabled=true;tapTempo.focus({preventScroll:true});
            ++timingRequests;
            try{
                const reply=await rpc({operation:'tapTempo'});
                if(!reply.ok)throw Error(reply.error||'Tap tempo unavailable');
                if(reply.arpTempoIntent!==undefined){const fence=BigInt(reply.arpTempoIntent);if(fence>arpTempoFence)arpTempoFence=fence;}
                tapTempo.dataset.status=reply.status;tapTempo.dataset.bpm=String(reply.bpm);
                tapTempo.title=`TAP tempo: ${String(reply.status).replace('_',' ')} at ${Number(reply.bpm).toFixed(1)} BPM. First tap arms; 200–2000 ms apart sets 30–300 BPM; over 3 s idle resets.`;
                if(reply.status==='applied'&&document.activeElement!==timingControls.syncBpm)timingControls.syncBpm.value=reply.bpm;
            }catch(e){notify(e.message);}
            finally{--timingRequests;tapTempo.disabled=false;}
        });
        syncModes.forEach((radio,index)=>{enable(radio);radio.addEventListener('change',()=>{if(radio.checked)setParameter('syncMode',index);});});
        for(const [id,element] of Object.entries(timingControls)){enable(element);element.addEventListener('change',()=>setParameter(id,element.type==='checkbox'?(element.checked?1:0):Number(element.value)));}
        for(const [id,min,max] of [['syncBpm',10,999],['syncBars',1,64],['syncNum',1,32],['syncDen',1,32]]){timingControls[id].min=min;timingControls[id].max=max;}

        const mapping=document.getElementById('keyMappingUI');
        mapping.innerHTML='<div class="mapping-tabs"><button class="tab-btn active">Keyboard</button></div><div class="mapping-scroll-container"><table class="mapping-table">'+Array.from({length:20},(_,i)=>`<tr><td>Loop ${i+1}</td><td>${i<10?'':'Shift+'}${(i+1)%10}</td></tr>`).join('')+'<tr><td>Global OD</td><td>+</td></tr><tr><td>Global SUB</td><td>-</td></tr><tr><td>STOP ALL</td><td>Space</td></tr><tr><td>Metronome</td><td>N</td></tr><tr><td>Retrigger selected loop</td><td>/</td></tr><tr><td>Multiply selected loop</td><td>&#92;</td></tr></table></div>';
        const midi=window.AionMidiSetup({rpc,notify:message=>notify(message),setMode:next=>{mode=next;}});
        let selected=0;
        const enabled = () => snapshot?.audioReady && Date.now()-advancedAt < 1000;
        const scheduler = new window.AionCommandQueue({ready:()=>enabled()||scheduler.items[0]?.metadata===true,
            run:async c=>{
                if(c.action==='equalizer')return sendEqualizer(c.track,c.eq);
                if(c.action==='compressor')return sendCompressor(c.track,c.compressor);
                if(c.action==='drive')return sendDrive(c.track,c.drive);
                if(c.action==='arp')return sendArp(c.track,c.arp);
                if(c.action==='delay')return sendDelay(c.track,c.delay);
                if(c.action==='reverb')return sendReverb(c.track,c.reverb);
                if(c.action==='dusk')return sendDusk(c.track,c.dusk);
                if(c.action==='zigZ')return sendZigZ(c.track,c.zigZ);
                if(c.action==='griz')return sendGriz(c.track,c.griz);
                if(c.action==='signalChain')return sendChain(c.track,c.order);
                if(c.action==='signalChainPreset')return sendChainPreset(c.track,c.preset,c.intent);
                if(c.action==='fullPreset')return sendFullPreset(c);
                if(c.action==='exportLoop'){
                    const reply=await rpc({operation:'exportLoop',track:c.track,generation:c.generation,waveformId:c.waveformId,filename:c.filename,format:c.format});
                    if(!reply.ok&&!reply.exportBusy)throw Error(reply.error||'WAV export unavailable');
                    if(reply.ok)error='';return;
                }
                if(c.action!=='renameLoop')return sendCommand(c.action,c.track,c.value);
                const reply=await rpc({operation:'renameLoop',track:c.track,name:c.name});
                if(!reply.ok)throw Error(reply.error||'Name was not changed');
            },notify:message=>notify(message)});
        const command=(action,track,value=0)=>scheduler.enqueue(()=>window.AionLoopControlWait(snapshot,action,track)?window.AionCommandQueue.wait:({action,track,value}),{track:action==='clearAll'?null:track,clearTrack:action==='clear',barrier:action==='clearAll'});
        const restoreHistory=(redo,id=null)=>scheduler.enqueue(()=>{
            if(id===null?snapshot.tracks.some(t=>t.state==='finalizing'):snapshot.tracks[id]?.state==='finalizing')return window.AionCommandQueue.wait;
            const target=id??snapshot[redo?'nextRedo':'nextUndo'],t=snapshot.tracks[target];
            // Original empty history is a no-op. Resolve at dispatch so a rapid
            // repeated gesture uses the last acknowledged depth, not stale UI.
            if(!t?.[redo?'redoCount':'undoCount']||!(['playing','stopped','stopping','queued'].includes(t.state)))return null;
            return {action:redo?(id===null?'redoGlobal':'redo'):(id===null?'undoGlobal':'undo'),track:id??0,value:0};
        },{track:id});
        const multiply=id=>scheduler.enqueue(()=>{
            const t=snapshot.tracks[id];
            if(t.state==='finalizing')return window.AionCommandQueue.wait;
            return t.length&&['playing','stopped','stopping','multiplying','queued'].includes(t.state)?{action:'multiply',track:id,value:0}:null;
        },{track:id});
        const merge=(id,source)=>{
            if(source==='')return;
            const src=Number(source);if(!Number.isInteger(src)||src<0||src>=20||src===id)return;
            scheduler.enqueue(()=>{
                if(snapshot.tracks.some(t=>t.state==='finalizing'))return window.AionCommandQueue.wait;
                return snapshot.tracks[src].length?{action:'merge',track:id,value:src}:null;
            },{track:id});
        };
        const mergeNotice=new window.AionMerge({current:()=>snapshot,confirm:message=>window.confirm(message),clear:(dest,source,serial)=>{
            stutter.cancelTrack(source);keyboard.cancelTrack(source);
            scheduler.enqueue(()=>({action:'clearMergedSource',track:dest,value:serial}),{track:source});
        }});
        const speedCommand=(track,value)=>{
            if(window.AionLoopControlWait(snapshot,'speed',track))return window.AionCommandQueue.wait;
            const sync=snapshot.syncMode!==0,rate=window.AionLoopSpeed(value,sync);
            if(rate===null)return null;
            const slider=document.getElementById(`loop-speed-slider-${track}`);
            if(slider&&(sync||document.activeElement!==slider))slider.value=rate;
            return {action:'speed',track,value:rate};
        };
        const halfSpeed=id=>scheduler.enqueue(()=>snapshot.tracks[id].length?speedCommand(id,snapshot.tracks[id].playbackRate===1?0.5:1):null,{track:id});
        const queueControl=(action,track,value)=>{if(enabled())scheduler.enqueue(()=>action==='speed'?speedCommand(track,value):({action,track,value}),{key:`${track}:${action}`,track});};
        const actionFor = t => t.state === 'empty' ? 'record' : t.state === 'stopped' ? 'play'
            : ['queued','stopping'].includes(t.state)?'stop'
            : t.state === 'playing' ? (mode === 'normal' ? 'stop' : mode) : 'finish';
        const notify = message => {error=String(message); status.textContent=error;};
        // Declared here so refresh() can never observe it in its temporal dead
        // zone; createSamplerUi is a hoisted declaration later in this scope.
        const samplerUi = createSamplerUi();
        if(saveProjectButton)saveProjectButton.addEventListener('click',async()=>{
            if(!snapshot)return notify('Audio is not ready to save');
            try{
                if(snapshot.projectSaveBusy){
                    const reply=await rpc({operation:'project',action:'cancel'});
                    if(!reply.ok)throw Error(reply.error||'Project save cancellation unavailable');
                    return;
                }
                const request={operation:'project',action:'save',
                    generation:snapshot.generation,expiresAt:Date.now()+4000};
                // Omitted means the native owner. Freshly typed text is admitted
                // as this save's explicit manifest name even before its change
                // command completes.
                if(projectNameEditor.isDirty())request.projectName=projectNameInput?.value??'';
                const reply=await rpc(request);
                if(!reply.ok)throw Error(reply.error||'Project save unavailable');
            }catch(e){notify(e.message);}
        });
        if(loadProjectButton)loadProjectButton.addEventListener('click',async()=>{
            if(!snapshot)return notify('Audio is not ready to open a project');
            try{
                // Admit a pending typed name before the open pins its session
                // witness, so blur-induced typing cannot race the archive read.
                await projectNameEditor.flush();
                if(snapshot.projectOpenBusy){
                    if(snapshot.projectOpenState==='awaitingReplace')return notify('Confirm or cancel the project replacement below');
                    const reply=await rpc({operation:'project',action:'cancel'});
                    if(!reply.ok)throw Error(reply.error||'Project open cancellation unavailable');
                    return;
                }
                const tracks=snapshot.tracks||[];
                const nonempty=tracks.some(t=>t.state!=='empty'||t.length||t.waveformId);
                const idle=tracks.every(t=>t.state==='empty'||t.state==='stopped');
                if(nonempty&&!idle)return notify('Project open requires idle stopped tracks; stop playback and retry');
                const reply=await rpc({operation:'project',action:'open',replace:nonempty});
                if(!reply.ok)throw Error(reply.error||'Project open unavailable');
            }catch(e){notify(e.message);}
        });
        if(exportRppButton)exportRppButton.addEventListener('click',async()=>{
            if(!snapshot)return notify('Audio is not ready to export a REAPER project');
            try{
                if(snapshot.reaperExportBusy)
                    return notify('A REAPER export is already in progress');
                const reply=await rpc({operation:'reaperExportPerformance',
                    generation:snapshot.generation,choose:true});
                if(!reply.ok)throw Error(reply.error||'REAPER export unavailable');
                error='';
            }catch(e){notify(e.message);}
        });
        if(reopenProjectButton)reopenProjectButton.addEventListener('click',async()=>{
            if(!snapshot)return notify('Audio is not ready to reopen a project');
            if(!snapshot.projectReopenAvailable)return notify('No recently saved or opened project is available');
            try{
                await projectNameEditor.flush();
                if(snapshot.projectOpenBusy){
                    if(snapshot.projectOpenState==='awaitingReplace')return notify('Confirm or cancel the project replacement below');
                    const reply=await rpc({operation:'project',action:'cancel'});
                    if(!reply.ok)throw Error(reply.error||'Project open cancellation unavailable');
                    return;
                }
                const tracks=snapshot.tracks||[];
                const nonempty=tracks.some(t=>t.state!=='empty'||t.length||t.waveformId);
                const idle=tracks.every(t=>t.state==='empty'||t.state==='stopped');
                if(nonempty&&!idle)return notify('Project open requires idle stopped tracks; stop playback and retry');
                // gui:true asks for the existing explicit filename confirmation on
                // a nonempty stopped session; replace:nonempty matches LOAD PROJ.
                const reply=await rpc({operation:'project',action:'reopen',replace:nonempty,
                    gui:true,generation:snapshot.generation});
                if(!reply.ok)throw Error(reply.error||'Project reopen unavailable');
            }catch(e){notify(e.message);}
        });
        if(forgetRecentButton)forgetRecentButton.addEventListener('click',async()=>{
            if(!snapshot)return notify('Audio is not ready to forget a project');
            if(!snapshot.projectReopenAvailable)return notify('No recently saved or opened project is available');
            try{
                const reply=await rpc({operation:'project',action:'forget'});
                if(!reply.ok)throw Error(reply.error||'Could not forget the recent project');
                notify(reply.projectReopenForgetStatus||'Forgot the recent project pointer');
            }catch(e){notify(e.message);}
        });
        recoverProjectButton.addEventListener('click',async()=>{
            if(!snapshot)return notify('Audio is not ready to recover an autosave');
            if(!snapshot.projectRecoveryAvailable)return notify('No autosave recovery is available');
            try{
                await projectNameEditor.flush();
                if(snapshot.projectOpenBusy){
                    if(snapshot.projectOpenState==='awaitingReplace')return notify('Confirm or cancel the project replacement below');
                    const reply=await rpc({operation:'project',action:'cancel'});
                    if(!reply.ok)throw Error(reply.error||'Project open cancellation unavailable');
                    return;
                }
                const tracks=snapshot.tracks||[];
                const nonempty=tracks.some(t=>t.state!=='empty'||t.length||t.waveformId);
                const idle=tracks.every(t=>t.state==='empty'||t.state==='stopped');
                if(nonempty&&!idle)return notify('Project recovery requires idle stopped tracks; stop playback and retry');
                const reply=await rpc({operation:'project',action:'recover',replace:nonempty,
                    gui:true,generation:snapshot.generation});
                if(!reply.ok)throw Error(reply.error||'Autosave recovery unavailable');
            }catch(e){notify(e.message);}
        });
        let projectOpenConfirmPending=false;
        const confirmProjectOpen=async()=>{
            if(!snapshot||snapshot.projectOpenState!=='awaitingReplace'||projectOpenConfirmPending)return;
            projectOpenConfirmPending=true;
            try{
                const reply=await rpc({operation:'project',action:'confirmOpen',
                    requestId:snapshot.projectOpenRequest,generation:snapshot.generation});
                if(!reply.ok)throw Error(reply.error||'Project replacement was refused');
            }catch(e){notify(e.message);}
            finally{projectOpenConfirmPending=false;}
        };
        projectOpenReplaceButton.addEventListener('click',confirmProjectOpen);
        projectOpenCancelButton.addEventListener('click',async()=>{
            if(!snapshot||snapshot.projectOpenState!=='awaitingReplace'||projectOpenConfirmPending)return;
            projectOpenConfirmPending=true;
            try{
                const reply=await rpc({operation:'project',action:'cancel'});
                if(!reply.ok)throw Error(reply.error||'Project open cancellation unavailable');
            }catch(e){notify(e.message);}
            finally{projectOpenConfirmPending=false;}
        });
        let timingRequests=0,arpTempoFence=0n;
        const equalizer=window.AionEqualizerUI({rpc,current:()=>snapshot,notify,
            enqueue:(track,eq,key)=>scheduler.enqueue(()=>({action:'equalizer',track,eq}),{track,key:key?`${track}:${key}`:undefined})});
        const compressor=window.AionCompressorUI({rpc,current:()=>snapshot,notify,equalizer,
            enqueue:(track,compressor,key)=>scheduler.enqueue(()=>({action:'compressor',track,compressor}),{track,key:key?`${track}:${key}`:undefined})});
        const drive=window.AionDriveUI({rpc,current:()=>snapshot,notify,equalizer,
            enqueue:(track,drive,key)=>scheduler.enqueue(()=>({action:'drive',track,drive}),{track,key:key?`${track}:${key}`:undefined})});
        const arp=window.AionArpUI({current:()=>snapshot,equalizer,
            enqueue:(track,arp,key)=>scheduler.enqueue(()=>timingRequests||BigInt(snapshot.arpTempoSeen??'0')<arpTempoFence||snapshot.tracks[track].arpBusy?window.AionCommandQueue.wait:({action:'arp',track,arp}),{track,key:key?`${track}:${key}`:undefined})});
        const delay=window.AionDelayUI({current:()=>snapshot,equalizer,
            enqueue:(track,delay,key)=>scheduler.enqueue(()=>snapshot.tracks[track].delayBusy?window.AionCommandQueue.wait:({action:'delay',track,delay}),{track,key:key?`${track}:${key}`:undefined})});
        const reverb=window.AionReverbUI({current:()=>snapshot,equalizer,
            enqueue:(track,reverb,key)=>scheduler.enqueue(()=>snapshot.tracks[track].reverbBusy?window.AionCommandQueue.wait:({action:'reverb',track,reverb}),{track,key:key?`${track}:${key}`:undefined})});
        const dusk=window.AionDuskUI({current:()=>snapshot,equalizer,
            enqueue:(track,dusk,key)=>scheduler.enqueue(()=>snapshot.tracks[track].duskBusy?window.AionCommandQueue.wait:({action:'dusk',track,dusk}),{track,key:key?`${track}:${key}`:undefined})});
        const zigz=window.AionZigZUI({current:()=>snapshot,equalizer,
            enqueue:(track,zigZ,key)=>scheduler.enqueue(()=>snapshot.tracks[track].zigZBusy?window.AionCommandQueue.wait:({action:'zigZ',track,zigZ}),{track,key:key?`${track}:${key}`:undefined})});
        const griz=window.AionGrizUI({current:()=>snapshot,equalizer,
            enqueue:(track,griz,key)=>scheduler.enqueue(()=>snapshot.tracks[track].grizBusy?window.AionCommandQueue.wait:({action:'griz',track,griz}),{track,key:key?`${track}:${key}`:undefined})});
        const signalChain=window.AionSignalChainUI({current:()=>snapshot,select:id=>equalizer.select(id),
            enqueue:(track,order)=>scheduler.enqueue(()=>({action:'signalChain',track,order}),{track}),
            enqueuePreset:(track,preset,intent)=>scheduler.enqueue(()=>({action:'signalChainPreset',track,preset,intent}),{track})});
        const rememberLoopFxFocus=active=>{
            if(!active||typeof active.closest!=='function'||active.closest('.main-tab-btn'))return;
            const desc=signalChain.focusDescriptor(active);
            lastLoopFxTabFocus=desc&&(desc.scope==='loop'||desc.scope==='live-loop')?desc:null;
        };
        document.addEventListener('focusin',event=>rememberLoopFxFocus(event.target),true);
        document.addEventListener('pointerdown',event=>{
            if(event.target?.closest?.('.main-tab-btn'))rememberLoopFxFocus(document.activeElement);
        },true);
        // File-defined effects: one generated panel built from the accepted
        // native descriptors, per-loop values and the native import chooser.
        const afx=window.AionAfxUI({rpc,current:()=>snapshot,notify:message=>notify(message),
            generation:()=>snapshot?.generation});
        // Original loop FULL PRESET selector: one native request per selection and
        // exact per-request pending/terminal reporting. No WebAudio/DSP here.
        const fullPreset=window.AionFullPresetUI({rpc,current:()=>snapshot,select:id=>equalizer.select(id),notify:message=>notify(message),
            enqueue:(resolve,options)=>scheduler.enqueue(resolve,options)});
        async function sendChain(track,order){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'signalChain',action:'set',track,order,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'Chain command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendChainPreset(track,preset,intent){
            signalChain.presetStarted(intent);
            try {
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            // A user chain preset carries its stable library ID; factory choices
            // keep the exact historical name request.
            const user=typeof preset==='string'&&preset.startsWith('user:');
            const request=user?{operation:'signalChain',action:'presetById',track,presetId:Number(preset.slice(5)),generation,expiresAt:Date.now()+3000}
                :{operation:'signalChain',action:'preset',track,preset,generation,expiresAt:Date.now()+3000};
            const reply=await rpc(request);
            if(!reply.ok)throw Error(reply.error||'Chain preset rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,resolve,reject,deadline:Date.now()+4000};});
            } finally {signalChain.presetSettled(intent);}
        }
        async function sendFullPreset(command){
            // Ordered by AionCommandQueue with the other scoped edits: older queued
            // work runs first, DEL/STOP/queue limits retire an unsent selection, and
            // exactly one native request is sent for this intent.
            if(fullPreset.model.current(command.track)!==command.intent)return;
            error='';
            try {
                const reply=await rpc({operation:'fullPreset',action:'apply',track:command.track,name:command.name,generation:command.generation});
                if(!reply.ok){fullPreset.model.fail(command.intent,reply.error||'Full preset command was rejected');notify(reply.error||'Full preset command was rejected');return;}
                fullPreset.model.setRequest(command.intent,reply.requestId);
            } catch(e) {
                // The bridge distinguishes a local never-dispatched failure from a
                // dispatched request whose reply was lost. The latter is unknown,
                // not a native refusal, and must stay unconfirmed.
                if(fullPreset.model.current(command.track)===command.intent)fullPreset.handleTransportError(command.intent,e);
            }
        }
        async function sendDelay(track,settings){
            delay.commandStarted(settings);
            try {
                if(!enabled())return;
                error='';const generation=snapshot.generation;
                const reply=await rpc({operation:'delay',track,...settings,generation,expiresAt:Date.now()+3000});
                if(!reply.ok)throw Error(reply.error||'Delay command rejected');
                await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,delayTrack:track,resolve,reject,deadline:Date.now()+4000};});
            } finally {delay.commandSettled(settings);}
        }
        async function sendDusk(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'dusk',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'Dusk command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,duskTrack:track,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendGriz(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'griz',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'griz command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,grizTrack:track,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendZigZ(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'zigZ',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'zigZ command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,zigZTrack:track,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendReverb(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'reverb',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'Reverb command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,reverbTrack:track,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendArp(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'arp',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'Arp command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,arpTrack:track,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendCompressor(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'compressor',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'Compressor command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendDrive(track,settings){
            if(!enabled())return;
            error='';const generation=snapshot.generation;
            const reply=await rpc({operation:'drive',track,...settings,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error);
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendEqualizer(track,eq){
            if(!enabled())return;
            error=''; // A fresh gesture recovers from the previous rejected edit.
            const generation=snapshot.generation;
            const reply=await rpc({operation:'equalizer',track,...eq,generation,expiresAt:Date.now()+3000});
            if(!reply.ok)throw Error(reply.error||'EQ command rejected');
            await new Promise((resolve,reject)=>{pending={id:reply.requestId,generation,resolve,reject,deadline:Date.now()+4000};});
        }
        async function sendMixer(fields, monitorOnly=false, action='set') {
            if (!snapshot) return null;
            let reply=null;
            error='';
            try {
                const request=monitorOnly
                    ?{operation:'mixer',action:'monitor',generation:snapshot.generation,...fields}
                    :{operation:'mixer',action,inputId:0,generation:snapshot.generation,...fields};
                reply=await rpc(request);
                if(!reply.ok)throw Error(reply.error||'Input mixer command rejected');
                inputFxMutationAccepted(fields,action,monitorOnly);
            } catch(e) {notify(e.message);}
            refresh();
            return reply;
        }
        inputSource.addEventListener('change',()=>sendMixer({sourceMode:inputSource.value}));
        inputLoopTap.addEventListener('change',()=>sendMixer({loopCaptureTap:inputLoopTap.value}));
        inputTrim.addEventListener('input',()=>{inputTrimValue.textContent=Number(inputTrim.value).toFixed(2);sendMixer({trim:Number(inputTrim.value)});});
        inputFader.addEventListener('input',()=>{inputFaderValue.textContent=Number(inputFader.value).toFixed(2);sendMixer({fader:Number(inputFader.value)});});
        inputPan.addEventListener('input',()=>{inputPanValue.textContent=Number(inputPan.value).toFixed(1);sendMixer({pan:Number(inputPan.value)});});
        inputMute.addEventListener('click',()=>{const strip=snapshot?.mixer?.inputs?.[0];if(strip)sendMixer({mute:!strip.mute});});
        inputSolo.addEventListener('click',()=>{const strip=snapshot?.mixer?.inputs?.[0];if(strip)sendMixer({solo:!strip.solo});});
        // Input FX strip, shared regular-effect panels and explicit input target
        // adapters. The regular effect catalog and panel provisioning live in
        // equalizer.js; no input-only catalog or approximate slider cards exist.
        const inputFxCatalog=window.AionEffectCatalog;
        function inputFxChainTitle(catalog){return `Manual FX Chain — ${catalog.map(effect=>effect.letter).join('/')}, up to four placements; other loop effects and Reverse are unavailable on inputs`;}
        const inputFxMetaByKey=Object.fromEntries(inputFxCatalog.map(effect=>[effect.key,effect]));
        const inputFxMetaByBackend=Object.fromEntries(inputFxCatalog.map(effect=>[effect.backend,effect]));
        // The regular loop-track row follows the canonical signal-chain order.
        // Filter it to the input-capable catalog so the input row keeps the same
        // familiar left-to-right effect order (Reverse stays loop-only).
        const inputFxRegularChainOrder='QCATFODBVKZG';
        const inputFxOrderedCatalog=[...inputFxRegularChainOrder]
            .map(letter=>inputFxCatalog.find(effect=>effect.letter===letter)).filter(Boolean)
            .concat(inputFxCatalog.filter(effect=>!inputFxRegularChainOrder.includes(effect.letter)));
        const inputFxOrderPattern=new RegExp('^['+inputFxCatalog.map(effect=>effect.letter).join('')+']{0,4}$');
        // Same labels/colours as the regular loop-track toggle hyperlinks.
        const inputFxToggleFallback={eq:['eQ','#4fd'],compressor:['Comp','lightgreen'],delay:['Dlay','green'],drive:['disTr','yellow'],fuzz:['Fuzz','orange'],reverb:['revB','lightblue'],dusk:['dusK','SlateBlue'],zigZ:['zigZ','#ff00ff'],griz:['Griz','gray']};
        const inputFxToggleMeta=meta=>{
            const fallback=inputFxToggleFallback[meta.key]||[String(meta.letter||''),'#888'];
            return {label:meta.toggle||fallback[0],color:meta.color||fallback[1]};
        };
        const inputFxPanelsBySlot=new Map(),inputFxEnabledIntents=new Map(),inputFxAddIntents=new Map();
        let inputFxActive=false,inputFxRenderKey='',inputFxLinkKey='',inputFxChainPresetKey='',inputFxChainSerial=0,inputFxRejectedChain=false,inputFxLayoutGeneration=null,inputFxMutationSerial=0,inputFxSnapshotSerial=0;
        const inputFxIntentKey=(slot,backend)=>`${slot}:${backend}`;
        function inputFxEffectiveEnabled(slot,backend,fallback){
            const key=inputFxIntentKey(slot,backend),intent=inputFxEnabledIntents.get(key);
            if(!intent)return !!fallback;
            if(intent.settled&&!!fallback===intent.value){inputFxEnabledIntents.delete(key);return !!fallback;}
            if(intent.settled&&inputFxSnapshotSerial>=intent.fence){inputFxEnabledIntents.delete(key);return !!fallback;}
            return intent.value;
        }
        function inputFxMutationAccepted(fields,action,monitorOnly){
            if(monitorOnly)return;
            if(action==='chain'||action==='applyChainPreset'||action==='applyPreset'){inputFxEnabledIntents.clear();inputFxAddIntents.clear();return;}
            if(action!=='fx'||Object.prototype.hasOwnProperty.call(fields||{},'enabled'))return;
            const slot=fields?.slot;
            if(typeof slot==='number')for(const [key,intent] of [...inputFxEnabledIntents])if(intent.slot===slot)inputFxEnabledIntents.delete(key);
        }
        async function setInputFxEnabled(slot,backend,value){
            if(!inputFxActive)return null;
            clearInputFxPresetSelection();
            const key=inputFxIntentKey(slot,backend),serial=(inputFxEnabledIntents.get(key)?.serial??0)+1;
            inputFxEnabledIntents.set(key,{value:!!value,serial,settled:false,fence:++inputFxMutationSerial,slot});
            const reply=await sendMixer({slot,backend,expectedBackend:backend,enabled:!!value},false,'fx');
            const intent=inputFxEnabledIntents.get(key);
            if(intent?.serial===serial){
                if(reply?.ok)intent.settled=true;
                else {inputFxEnabledIntents.delete(key);refresh();}
            }
            return reply;
        }
        function inputFxSlots(){
            return [...(snapshot?.mixer?.inputs?.[0]?.fxSlots??[])].sort((a,b)=>a.slot-b.slot);
        }
        function inputFxEntry(slot,backend){
            return (snapshot?.mixer?.inputs?.[0]?.fxSlots??[]).find(fx=>fx.slot===slot&&fx.backend===backend)||null;
        }
        function inputFxPlacement(backend){
            return inputFxSlots().find(fx=>fx.backend===backend)||null;
        }
        function inputFxFirstEmptySlot(){
            const used=new Set(inputFxSlots().map(fx=>fx.slot));
            for(let slot=0;slot<4;++slot)if(!used.has(slot))return slot;
            return -1;
        }
        async function inputFxAddPlacement(meta){
            if(!inputFxActive||!enabled())return null;
            const slot=inputFxFirstEmptySlot();
            if(slot<0){
                notify(`Input 0 FX chain is full (4 placements). Remove an effect before adding ${meta.name}.`);
                return null;
            }
            clearInputFxPresetSelection();
            const reply=await sendMixer({slot,backend:meta.backend,expectedBackend:'empty',enabled:true},false,'fx');
            if(!reply?.ok)notify(reply?.error||`Input ${meta.name} could not be added`);
            return reply;
        }
        function inputFxUnknownSlots(list=inputFxSlots()){
            return list.filter(fx=>!inputFxMetaByBackend[fx.backend]);
        }
        function inputFxStoredPreset(fx){
            const value=String(fx?.preset??'');
            return value.trim()?value:'';
        }
        function clearInputFxPresetSelection(){
            inputFxPresetSelection='';showInputFxPresetSelection();
        }
        function createInputFxTarget(meta,slot){
            const backend=meta.backend;
            const identity=snapshot=>`${snapshot?.generation??0}:0:${slot}:${backend}`;
            const state=snapshot=>{
                const fx=snapshot?.mixer?.inputs?.[0]?.fxSlots?.find(item=>item.slot===slot&&item.backend===backend);
                if(!fx)return null;
                const values={...(fx.parameters||{})},enabled=inputFxEffectiveEnabled(slot,backend,fx.enabled);
                if(meta.key==='eq')return {enabled,preset:fx.preset||'',values};
                if(meta.key==='delay'){values.sync=Number(values.sync??0);return {enabled,preset:fx.preset||'',values};}
                if(meta.key==='reverb')return {enabled,preset:fx.preset||'',engine:'convolution',values};
                return {enabled,preset:fx.preset||'',values};
            };
            const dispatch=(action,data={},key)=>{
                if(!inputFxActive)return Promise.resolve(null);
                if(action==='toggle')return setInputFxEnabled(slot,backend,!inputFxEffectiveEnabled(slot,backend,!!inputFxEntry(slot,backend)?.enabled));
                clearInputFxPresetSelection();
                let fields={};
                if(action==='preset'){
                    if(meta.key==='eq'){
                        if(!window.AionEqPresetValues?.(String(data.preset)))return Promise.resolve({ok:false,error:'Unknown input EQ preset'});
                        fields={preset:String(data.preset)};
                    }else fields={preset:String(data.preset)};
                }
                else if(action==='reset')fields={reset:true};
                else if(action==='width')fields={width:{band:Number(data.band),edge:Number(data.edge)}};
                else if(action==='set'){
                    if(meta.key==='eq'||meta.key==='compressor'||meta.key==='drive'||meta.key==='fuzz')fields={parameters:data.values||{}};
                    else if(data.parameter!==undefined)fields={parameters:{[data.parameter]:Number(data.value)}};
                    else fields={parameters:data.values||{}};
                }
                return sendMixer({slot,backend,expectedBackend:backend,...fields},false,'fx');
            };
            return {
                kind:'input',key:meta.key,document:document,
                inputId:0,slot,backend,
                id:name=>`native-input-0-fx-${slot}-${name}`,
                mount:null,capabilities:{presets:true,exactRepeats:false,machineEngine:false},
                variant:meta.key==='fuzz'?{name:'fuzz',code:'F',color:'orange'}:{name:'distortion',code:'T',color:'yellow'},
                label:()=>`Input 0 · FX ${slot+1} — ${meta.key==='eq'?'EQ (10-Band) (Q)':meta.key==='compressor'?'COMPRESSOR (C)':meta.key==='delay'?'DELAY (D)':meta.key==='drive'?'DISTORTION (T)':meta.key==='fuzz'?'FUZZ (F)':meta.key==='reverb'?'CONV. REVERB (B)':meta.key==='zigZ'?'ZIGZ PAN (Z)':meta.key==='griz'?'GRIZ (G)':'DUSK (K)'}`,
                identity,state,
                ready:snapshot=>inputFxActive&&!!snapshot?.audioReady,
                dispatch,
                toggle:element=>setInputFxEnabled(slot,backend,!!element?.checked),
                curve:snapshot=>{
                    if(meta.key==='eq')return rpc({operation:'equalizer',action:'curve',inputId:0,slot});
                    if(meta.key==='compressor')return rpc({operation:'compressor',action:'curve',inputId:0,slot});
                    return Promise.resolve({ok:false,error:'No curve for this effect'});
                },
                midiBound:()=>false,
                syncField:(element,ownerChanged,force)=>ownerChanged||force||!element||document.activeElement!==element,
                onEdit:clearInputFxPresetSelection
            };
        }
        function labelInputFxPlacementControls(wrapper,meta,slot){
            const module=wrapper.querySelector?.('.retro-module');
            if(!module)return;
            const prefix=`Input 0 FX placement ${slot+1} ${meta.name}`,slotPrefix=`native-input-0-fx-${slot}-`;
            const setLabel=(control,label)=>{
                if(!control||!label||control.getAttribute('aria-label')===label)return;
                control.setAttribute('aria-label',label);
            };
            for(const control of module.querySelectorAll('input,select,button,textarea,canvas,[role="application"],[tabindex]')){
                const id=String(control.id||''),tag=String(control.tagName||'').toUpperCase();
                if(tag==='INPUT'&&id.startsWith(slotPrefix)&&id.endsWith('-enabled')){
                    setLabel(control,`${prefix} enabled`);
                    continue;
                }
                if(tag==='SELECT'&&id.startsWith(slotPrefix+'sel_')&&!id.endsWith('_engine')){
                    setLabel(control,`${prefix} preset`);
                    continue;
                }
                const current=String(control.getAttribute('aria-label')||'');
                if(current===prefix||current.startsWith(prefix+' '))continue;
                let base=current;
                if(!base&&control.id){
                    const associated=module.querySelector(`label[for="${control.id}"]`);
                    if(associated)base=String(associated.textContent||'').trim();
                }
                if(!base&&typeof control.closest==='function'){
                    const holder=control.closest('label');
                    if(holder)base=String(holder.textContent||'').trim();
                }
                if(!base)base=String(control.textContent||'').trim();
                if(base.startsWith(meta.name+' '))base=base.slice(meta.name.length+1);
                setLabel(control,base?`${prefix} ${base}`:prefix);
            }
        }
        function buildInputFxPanel(fx,meta){
            const slot=fx.slot,backend=fx.backend;
            const wrapper=document.createElement('section');
            wrapper.className='input-fx-placement';
            wrapper.setAttribute('aria-label',`Input 0 FX placement ${slot+1} ${meta.name} (${meta.letter})`);
            wrapper.dataset.inputSlot=String(slot);wrapper.dataset.backend=backend;wrapper.dataset.effect=meta.key;
            const header=document.createElement('div');header.className='input-fx-placement-header';
            const label=document.createElement('span');label.textContent=`FX ${slot+1} · ${meta.name} (${meta.letter})`;
            const status=document.createElement('span');status.className='input-fx-placement-state';status.id=`native-input-0-fx-${slot}-state`;
            status.setAttribute('role','status');status.setAttribute('aria-live','polite');
            const clear=document.createElement('button');clear.type='button';clear.className='small';clear.textContent='CLEAR SLOT';
            clear.setAttribute('aria-label',`Clear input FX slot ${slot+1}`);clear.dataset.inputFxClear=String(slot);
            clear.addEventListener('click',()=>{
                if(!inputFxActive||!enabled())return;
                clearInputFxPresetSelection();
                const current=inputFxEntry(slot,backend);
                sendMixer({slot,backend:'empty',expectedBackend:current?.backend??backend},false,'fx');
            });
            header.append(label,status,clear);
            const mount=document.createElement('div');mount.className='input-fx-panel-mount';
            wrapper.append(header,mount);
            const target=createInputFxTarget(meta,slot);target.mount=mount;
            const panel=window.AionCreateEffectPanel({key:meta.key,target,rpc,current:()=>snapshot,notify});
            window.AionFxNavigation?.addReturn(panel.module,()=>input,'Return to Input 0');
            labelInputFxPlacementControls(wrapper,meta,slot);
            return {slot,backend,meta,wrapper,panel,clear,status};
        }
        // A native placement this UI cannot represent (unknown/future backend or
        // an unavailable panel factory) is still shown and clearable. Its slot is
        // never silently removed from the chain display or from an unchanged edit.
        function buildInputFxUnavailable(fx,reason){
            const slot=fx.slot,backend=fx.backend;
            const wrapper=document.createElement('section');
            wrapper.className='input-fx-placement';
            wrapper.setAttribute('aria-label',`Input 0 FX placement ${slot+1} ${backend} unavailable`);
            wrapper.dataset.inputSlot=String(slot);wrapper.dataset.backend=backend;wrapper.dataset.effect='unavailable';
            const header=document.createElement('div');header.className='input-fx-placement-header';
            const label=document.createElement('span');label.textContent=`FX ${slot+1} · ${backend}`;
            const status=document.createElement('span');status.className='input-fx-placement-state';status.id=`native-input-0-fx-${slot}-state`;
            status.setAttribute('role','status');status.setAttribute('aria-live','polite');status.textContent=reason;
            status.dataset.enabled='false';
            const clear=document.createElement('button');clear.type='button';clear.className='small';clear.textContent='CLEAR SLOT';
            clear.setAttribute('aria-label',`Clear input FX slot ${slot+1}`);clear.dataset.inputFxClear=String(slot);
            clear.addEventListener('click',()=>{
                if(!inputFxActive||!enabled())return;
                clearInputFxPresetSelection();
                const current=inputFxEntry(slot,backend);
                sendMixer({slot,backend:'empty',expectedBackend:current?.backend??backend},false,'fx');
            });
            header.append(label,status,clear);wrapper.append(header);
            return {slot,backend,meta:null,wrapper,panel:{update(){},destroy(){}},clear,status,unavailable:reason};
        }
        function openInputFxTarget(entry){
            document.getElementById('native-fx-tab-input-0')?.click();
            const element=entry?.wrapper||inputFxPanel;
            const sticky=document.querySelector('.sticky-top');
            element.style.scrollMarginTop=`${Math.ceil(sticky?.getBoundingClientRect().height||0)+16}px`;
            element.scrollIntoView({behavior:'instant',block:'start'});
        }
        function openInputFxSummary(){
            const fx=inputFxSlots().find(item=>inputFxEffectiveEnabled(item.slot,item.backend,!!item.enabled));
            openInputFxTarget(fx?inputFxPanelsBySlot.get(fx.slot):null);
        }
        function activateInputFxSummary(event){
            if(event?.type==='keydown'){
                if(event.key!=='Enter'&&event.key!==' '&&event.code!=='Space')return;
                event.preventDefault();
                event.stopPropagation();
                if(event.repeat)return;
            }
            openInputFxSummary();
        }
        function bindInputFxSummaryControls(controls){
            for(const control of controls||[]){
                if(!control)continue;
                control.addEventListener('click',activateInputFxSummary);
                control.addEventListener('keydown',activateInputFxSummary);
            }
        }
        function updateInputFxActiveCount(){
            const list=inputFxSlots();
            const activeList=list.filter(fx=>inputFxEffectiveEnabled(fx.slot,fx.backend,!!fx.enabled));
            const named=activeList.map(fx=>({fx,preset:inputFxStoredPreset(fx)})).filter(item=>item.preset);
            const text=`${activeList.length}/${list.length} ACTIVE`,enabled=String(activeList.length>0);
            const details=named.length?' · '+named.map(({fx,preset})=>{
                const meta=inputFxMetaByBackend[fx.backend];
                return `FX ${fx.slot+1} ${meta?.letter??fx.backend}: ${preset}`;
            }).join('; '):'';
            const title=`Input 0 FX chain: ${activeList.length} of ${list.length} placements active${details}`;
            for(const count of [inputFxScopeActiveCount]){
                if(!count)continue;
                count.textContent=text;
                count.dataset.enabled=enabled;
                count.title=title;
                count.setAttribute('aria-label',title);
            }
        }
        function inputFxControlKey(active,slot){
            const id=String(active?.id??''),prefix=`native-input-0-fx-${slot}-`;
            if(id.startsWith(prefix))return id.slice(prefix.length);
            if(active?.dataset?.inputFxClear!==undefined)return 'clear';
            if(typeof active?.getAttribute==='function'&&active.getAttribute('data-input-fx-clear')!==null)return 'clear';
            return '';
        }
        function inputFxFocusDescriptor(active){
            if(!active||typeof active.closest!=='function')return null;
            const wrapper=active.closest('.input-fx-placement');
            if(!wrapper||(typeof inputFxPanels.contains==='function'&&!inputFxPanels.contains(wrapper)))return null;
            const slot=Number(wrapper.dataset?.inputSlot),backend=String(wrapper.dataset?.backend??'');
            if(!Number.isInteger(slot)||!backend)return null;
            return {slot,backend,control:inputFxControlKey(active,slot)};
        }
        function inputFxFocusDecision(focus,previous,next){
            if(!focus||!focus.control)return null;
            const exact=next.find(fx=>fx.slot===focus.slot&&fx.backend===focus.backend);
            if(exact)return {slot:exact.slot,backend:exact.backend,control:focus.control};
            const before=(previous||[]).filter(fx=>fx.backend===focus.backend);
            const moved=next.filter(fx=>fx.backend===focus.backend);
            if(before.length===1&&moved.length===1)return {slot:moved[0].slot,backend:moved[0].backend,control:focus.control};
            return null;
        }
        function inputFxFocusFallback(){
            if(inputFxChain&&!inputFxChain.disabled&&typeof inputFxChain.focus==='function')return inputFxChain;
            for(const summary of [inputFxScopeActiveCount])
                if(summary&&!summary.disabled&&typeof summary.focus==='function')return summary;
            return null;
        }
        function restoreInputFxFocus(focus,previous,next){
            const destination=inputFxFocusDecision(focus,previous,next);
            if(destination){
                const entry=[...inputFxPanelsBySlot.values()].find(item=>item.slot===destination.slot&&item.backend===destination.backend);
                const control=entry?(destination.control==='clear'?entry.clear:entry.wrapper.querySelector?.(`[id="native-input-0-fx-${destination.slot}-${destination.control}"]`)):null;
                if(control&&!control.disabled&&typeof control.focus==='function'){
                    control.focus({preventScroll:true});
                    return;
                }
            }
            const fallback=inputFxFocusFallback();
            if(fallback)fallback.focus({preventScroll:true});
        }
        function renderInputFxPanels(active=inputFxActive){
            inputFxActive=active;
            const list=inputFxSlots();
            const key=list.map(fx=>`${fx.slot}:${fx.backend}`).join('|');
            let focusRestore=null,focusPrevious=null;
            if(key!==inputFxRenderKey){
                focusRestore=inputFxFocusDescriptor(document.activeElement);
                focusPrevious=[...inputFxPanelsBySlot.values()].map(entry=>({slot:entry.slot,backend:entry.backend}));
                for(const entry of inputFxPanelsBySlot.values())entry.panel.destroy?.();
                for(const intentKey of [...inputFxEnabledIntents.keys()])if(!list.some(fx=>inputFxIntentKey(fx.slot,fx.backend)===intentKey))inputFxEnabledIntents.delete(intentKey);
                inputFxRenderKey=key;inputFxPanels.replaceChildren();inputFxPanelsBySlot.clear();
                if(!list.length){
                    const note=document.createElement('p');note.className='input-fx-empty';
                    note.textContent='No input effects. Edit CHAIN or apply an input preset on the INPUT 0 strip.';
                    inputFxPanels.append(note);
                }
                for(const fx of list){
                    const meta=inputFxMetaByBackend[fx.backend];
                    let entry;
                    if(!meta)entry=buildInputFxUnavailable(fx,'Unknown native effect; preserved. Use CLEAR SLOT to remove it.');
                    else{
                        try{entry=buildInputFxPanel(fx,meta);}
                        catch(e){entry=buildInputFxUnavailable(fx,`Panel unavailable: ${e.message||e}`);}
                    }
                    inputFxPanelsBySlot.set(fx.slot,entry);
                    inputFxPanels.append(entry.wrapper);
                }
            }
            for(const entry of inputFxPanelsBySlot.values()){
                entry.panel.update();
                entry.clear.disabled=!active;
                if(!entry.meta)continue;
                labelInputFxPlacementControls(entry.wrapper,entry.meta,entry.slot);
                const fx=inputFxEntry(entry.slot,entry.backend);
                const enabledState=inputFxEffectiveEnabled(entry.slot,entry.backend,!!fx?.enabled);
                const preset=inputFxStoredPreset(fx);
                const state=enabledState?'ACTIVE':'BYPASSED';
                const statusText=preset?`${state} · ${preset}`:state;
                const statusLabel=`Input 0 FX placement ${entry.slot+1} ${statusText}`;
                const statusTitle=preset?`${state} · stored preset: ${preset}`:'';
                const enabledFlag=String(enabledState);
                // A live region must only mutate when the announced state or
                // stored preset actually changes, never on every 66ms poll.
                if(entry.status.textContent!==statusText)entry.status.textContent=statusText;
                if(entry.status.dataset.enabled!==enabledFlag)entry.status.dataset.enabled=enabledFlag;
                if(entry.status.title!==statusTitle)entry.status.title=statusTitle;
                if(entry.status.getAttribute('aria-label')!==statusLabel)entry.status.setAttribute('aria-label',statusLabel);
            }
            updateInputFxActiveCount();
            if(focusRestore)restoreInputFxFocus(focusRestore,focusPrevious,list);
        }
        function syncInputFxStrip(active){
            if(!snapshot)return;
            const list=inputFxSlots();
            if(inputFxLayoutGeneration!==snapshot.generation){inputFxLayoutGeneration=snapshot.generation;++inputFxChainSerial;inputFxRejectedChain=true;inputFxAddIntents.clear();}
            const described=list.map(fx=>({fx,meta:inputFxMetaByBackend[fx.backend]}));
            const unknown=described.filter(item=>!item.meta);
            const order=described.map(item=>item.meta?.letter||'?').join('');
            inputFxChain.disabled=inputFxChainPreset.disabled=inputFxScopeChainPreset.disabled=inputFxOpen.disabled=!active;
            if(inputFxRejectedChain||document.activeElement!==inputFxChain)inputFxChain.value=order;
            const chainTitle=unknown.length
                ?`Unknown input FX placement(s) preserved: ${unknown.map(item=>item.fx.backend).join(', ')}. Chain edits are rejected until those slots are cleared individually.`
                :inputFxChainTitle(inputFxCatalog);
            if(inputFxChain.title!==chainTitle)inputFxChain.title=chainTitle;
            if(inputFxMixinLink){const mixin=`mixin time: ${fxMixTimeSel?.value||'2s'}`;if(inputFxMixinLink.textContent!==mixin)inputFxMixinLink.textContent=mixin;}
            const key=JSON.stringify(list.map(fx=>[fx.slot,fx.backend]));
            if(key!==inputFxLinkKey){
                inputFxLinkKey=key;inputFxLinks.replaceChildren();
                // The chain owns membership/order; bypass never removes a link.
                // Unknown native placements stay in their exact slot position.
                for(const fx of list){
                    const meta=inputFxMetaByBackend[fx.backend];
                    const holder=document.createElement('span');holder.className='input-fx-link';
                    if(!meta){
                        holder.style.color='#f66';holder.dataset.unavailable='true';holder.dataset.slot=String(fx.slot);
                        const toggle=document.createElement('input');toggle.type='checkbox';toggle.disabled=true;toggle.dataset.backend=fx.backend;
                        toggle.setAttribute('aria-label',`Input FX placement ${fx.slot+1} ${fx.backend} unavailable`);
                        toggle.title=`Unknown effect ${fx.backend}; preserved`;
                        const link=document.createElement('button');link.type='button';link.className='effect-link';link.textContent='?';link.disabled=true;
                        link.dataset.backend=fx.backend;link.dataset.letter='';link.dataset.unavailable='true';
                        link.title=`Unknown effect backend ${fx.backend}; preserved`;
                        link.setAttribute('aria-label',`Input FX placement ${fx.slot+1} ${fx.backend} unavailable`);
                        holder.append(toggle,link);inputFxLinks.append(holder);continue;
                    }
                    const toggleMeta=inputFxToggleMeta(meta);
                    holder.style.color=toggleMeta.color;holder.dataset.effectKey=meta.key;holder.dataset.slot=String(fx.slot);
                    const toggle=document.createElement('input');toggle.type='checkbox';toggle.dataset.backend=meta.backend;
                    const link=document.createElement('button');link.type='button';link.className='effect-link';
                    link.textContent=toggleMeta.label;link.dataset.backend=meta.backend;link.dataset.letter=String(meta.letter);
                    toggle.addEventListener('change',async()=>{
                        if(!inputFxActive||!enabled()){syncInputFxStrip(inputFxActive);return;}
                        const placed=inputFxEntry(fx.slot,meta.backend);
                        if(placed)await setInputFxEnabled(placed.slot,meta.backend,toggle.checked);
                        else if(toggle.checked){
                            inputFxAddIntents.set(meta.backend,true);
                            const reply=await inputFxAddPlacement(meta);
                            if(!reply?.ok)inputFxAddIntents.delete(meta.backend);
                        }else inputFxAddIntents.delete(meta.backend);
                        syncInputFxStrip(inputFxActive);
                        document.getElementById('native-fx-tab-input-0')?.click();
                    });
                    link.addEventListener('click',()=>{
                        const placed=inputFxEntry(fx.slot,meta.backend);
                        if(placed)openInputFxTarget(inputFxPanelsBySlot.get(placed.slot));
                    });
                    holder.append(toggle,link);inputFxLinks.append(holder);
                }
            }
            for(const holder of inputFxLinks.children){
                const toggle=holder.children[0],link=holder.children[1];
                if(holder.dataset.unavailable==='true'){
                    const fx=list.find(item=>item.slot===Number(holder.dataset.slot)&&item.backend===toggle.dataset.backend);
                    holder.dataset.placed=fx?'unknown':'false';
                    toggle.dataset.placed=holder.dataset.placed;link.dataset.placed=holder.dataset.placed;
                    if(fx)toggle.checked=!!fx.enabled;
                    continue;
                }
                const meta=inputFxMetaByBackend[toggle.dataset.backend];
                const placed=inputFxEntry(Number(holder.dataset.slot),meta.backend);
                if(placed)inputFxAddIntents.delete(meta.backend);
                holder.dataset.placed=placed?'true':'false';
                const checked=placed?inputFxEffectiveEnabled(placed.slot,meta.backend,!!placed.enabled):!!inputFxAddIntents.get(meta.backend);
                if(toggle.checked!==checked)toggle.checked=checked;
                toggle.disabled=!active;
                toggle.dataset.slot=placed?String(placed.slot):'';
                const toggleMeta=inputFxToggleMeta(meta);
                toggle.title=placed?`Toggle ${toggleMeta.label}`:`Add ${meta.name} to the input chain`;
                toggle.setAttribute('aria-label',placed?`Input ${meta.name} placement ${placed.slot+1} enabled`:`Add Input ${meta.name}`);
                link.disabled=!active||!placed;
                link.dataset.slot=placed?String(placed.slot):'';
                link.dataset.placed=holder.dataset.placed;
                toggle.dataset.placed=holder.dataset.placed;
                link.title=placed?'Go to Controls':`${meta.name} is not in the input chain`;
                link.setAttribute('aria-label',placed?`Go to Input ${meta.name} placement ${placed.slot+1} Controls`:`Input ${meta.name} is not in the input FX chain`);
            }
            // Factory order-only presets are listed in full, never filtered or
            // truncated; ones INPUT 0 cannot apply are marked disabled with the
            // reason in their title. Native still rejects hand-typed orders and
            // stale saved preset IDs with the honest error surfaced. Saved input
            // presets contribute order-only chain recall via applyChainPreset.
            // The native snapshot catalog now mixes factory entries (kind
            // "factory", no id) with the shared user chain library (kind "user",
            // stable id). Only factory entries belong to the historical
            // name-based path; user entries are sourced once from the mixer
            // library so each preset has exactly one id-based option.
            const factoryPresets=(snapshot.chainPresets??[]).filter(p=>p.kind!=='user'&&p.id==null).map(p=>({name:p.name,order:String(p.order??''),kind:'factory'}));
            const savedPresets=(snapshot.mixer?.presets??[]).map(p=>({name:p.name,id:p.id,kind:'saved'}));
            const userChainPresets=(snapshot.mixer?.chainPresets??[]).map(p=>({name:p.name,id:p.id,order:String(p.order??''),kind:'userChain'}));
            const presets=[...factoryPresets,...savedPresets,...userChainPresets];
            const presetKey=JSON.stringify(presets);
            if(presetKey!==inputFxChainPresetKey){
                inputFxChainPresetKey=presetKey;
                for(const select of [inputFxChainPreset,inputFxScopeChainPreset]){
                    const placeholder=document.createElement('option');placeholder.value='';placeholder.textContent='CHAIN PRESET';
                    select.replaceChildren(placeholder);
                    for(const preset of presets){
                        const option=document.createElement('option');
                        if(preset.kind==='factory'||preset.kind==='userChain'){
                            // Applicability mirrors what native can accept for INPUT 0:
                            // only catalog letters and at most four placements. The
                            // option stays listed (label/layout unchanged) but is
                            // marked unavailable instead of offering a doomed choice.
                            const order=String(preset.order??'').toUpperCase();
                            const applicable=inputFxOrderPattern.test(order);
                            const loopOnly=[...new Set([...order].filter(letter=>!inputFxCatalog.some(effect=>effect.letter===letter)))];
                            const reasons=[loopOnly.length?`loop-only ${loopOnly.join('/')}`:'',order.length>4?'more than four placements':''].filter(Boolean);
                            option.value=(preset.kind==='factory'?'factory:':'chain:')+preset.name;
                            option.textContent='[CHAIN] '+preset.name;
                            if(preset.kind==='userChain')option.value='chain:'+preset.id;
                            option.disabled=!applicable;
                            option.title=applicable?`Chain order only: ${preset.order}`:`Unavailable on INPUT 0: ${reasons.join(' and ')} (${order||'empty'})`;
                        }else{
                            option.value='preset:'+preset.id;option.textContent='[CHAIN] '+preset.name;
                            option.title='Order only; keep current input FX settings';
                        }
                        select.append(option);
                    }
                }
            }
            inputFxChainPreset.title=inputFxScopeChainPreset.title='Load chain order only; keep current effect settings';
            updateInputFxActiveCount();
        }
        async function applyInputFxOrder(order,presetId=null,presetKind='saved'){
            const serial=++inputFxChainSerial,generation=snapshot?.generation;
            inputFxRejectedChain=false;
            const unknown=inputFxUnknownSlots();
            if(unknown.length){
                // The chain text cannot represent a native placement this UI does
                // not know. Reject atomically instead of letting native truncate it.
                inputFxRejectedChain=true;
                notify(`Input 0 FX chain contains ${unknown.map(fx=>fx.backend).join(', ')}, which this UI cannot represent. No chain change was sent; clear those slots individually first.`);
                syncInputFxStrip(inputFxActive);return;
            }
            if(presetId===null&&!inputFxOrderPattern.test(order)){
                notify('Use up to four input effect letters: '+inputFxCatalog.map(effect=>effect.letter).join(' ')+'; other loop effects and Reverse are unavailable on inputs');
                inputFxRejectedChain=true;syncInputFxStrip(inputFxActive);return;
            }
            const action=presetId===null?'chain':(presetKind==='userChain'?'applyUserChainPreset':'applyChainPreset');
            const reply=await sendMixer(presetId===null?{order}:{presetId},false,action);
            if(serial!==inputFxChainSerial||generation!==snapshot?.generation)return;
            inputFxRejectedChain=!reply?.ok;
            if(reply?.ok)clearInputFxPresetSelection();
            syncInputFxStrip(inputFxActive);
        }
        function selectInputFxChainPreset(select){
            const value=select.value;
            let pending=null;
            if(value.startsWith('preset:'))pending=applyInputFxOrder(null,Number(value.slice(7)));
            else if(value.startsWith('chain:'))pending=applyInputFxOrder(null,Number(value.slice(6)),'userChain');
            else if(value.startsWith('factory:')){
                const name=value.slice(8),preset=(snapshot?.chainPresets??[]).find(item=>String(item.name)===name);
                if(preset)pending=applyInputFxOrder(String(preset.order??'').toUpperCase());
                else notify('Unknown factory chain preset');
            }else if(value)pending=applyInputFxOrder(value);
            inputFxChainPreset.value='';inputFxScopeChainPreset.value='';
            return pending;
        }
        inputFxChain.addEventListener('change',()=>applyInputFxOrder(inputFxChain.value.trim().toUpperCase()));
        inputFxChain.addEventListener('input',()=>{++inputFxChainSerial;inputFxRejectedChain=false;});
        inputFxChainPreset.addEventListener('change',()=>selectInputFxChainPreset(inputFxChainPreset));
        inputFxScopeChainPreset.addEventListener('change',()=>selectInputFxChainPreset(inputFxScopeChainPreset));
        inputFxOpen.addEventListener('click',()=>openInputFxTarget(null));
        inputFxMixinLink.addEventListener('click',()=>{fxMixTimeSel?.focus();});
        bindInputFxSummaryControls([inputFxScopeActiveCount]);
        monitorLevel.addEventListener('input',()=>{monitorLevelValue.textContent=Number(monitorLevel.value).toFixed(2);sendMixer({monitorLevel:Number(monitorLevel.value)},true);});
        async function setParameter(id, value) {
            const timing=['syncBpm','syncMode','syncBars','syncNum','syncDen','countInVisual','countInAudio','autoPlayAfterRecord'].includes(id);
            if(timing)++timingRequests;
            try {const reply=await rpc({operation:'setParameter',id,value});if(!reply.ok)throw Error(reply.error);
                if(timing&&reply.arpTempoIntent!==undefined){const fence=BigInt(reply.arpTempoIntent);if(fence>arpTempoFence)arpTempoFence=fence;}}
            catch(e) {notify(e.message);}
            finally {if(timing)--timingRequests;}
        }
        async function sendCommand(action, track, value=0) {
            if (!enabled()) return;
            if (['overdub','substitute'].includes(action) && snapshot.tracks[track].playbackRate!==1) {notify('Reset loop speed to 1.0x before overdub or substitute.');return;}
            if(action==='record'&&snapshot.syncMode===1&&Math.round(snapshot.gridLength*snapshot.sampleRate)>snapshot.freeFrames){notify('Static loop length exceeds available recording capacity. Reduce bars or clear a loop.');return;}
            busy=true; error=''; refresh();
            try {
                const generation=snapshot.generation;
                const reply=await rpc({operation:'loop',action,track,value,generation,expiresAt:Date.now()+3000});
                if(!reply.ok)throw Error(reply.error || 'Command was not queued');
                await new Promise((resolve,reject) => {pending={id:reply.requestId,generation,resolve,reject,deadline:Date.now()+4000};});
            } catch(e) {notify(e.message);}
            finally {busy=false;refresh();}
        }
        master.addEventListener('input', () => {output.querySelector('#native-master-value').textContent=Number(master.value).toFixed(2);setParameter('masterGain',Number(master.value));});
        const toggleMasterRecord=async()=>{
            if(!enabled()||!snapshot)return;
            const state=snapshot.masterRecordState||'idle';
            if(state==='choosing'||snapshot.masterRecordSaveBusy)return;
            const active=state==='starting'||state==='recording'||state==='stopping';
            error='';
            try{
                const reply=await rpc(active
                    ?{operation:'masterRecord',action:'stop'}
                    :{operation:'masterRecord',action:'start',local:true,generation:snapshot.generation});
                if(!reply.ok)throw Error(reply.error||'RECORD MASTER was not accepted');
            }catch(e){notify(e.message);}
            refresh();
        };
        if(masterRecBtn)masterRecBtn.addEventListener('click',toggleMasterRecord);
        const exportMasterTake=async()=>{
            if(!enabled()||!snapshot)return;
            const state=snapshot.masterRecordState||'idle';
            if(state==='choosing'||snapshot.masterRecordSaveBusy)return;
            if(state!=='saved'||!snapshot.masterRecordLocal||!snapshot.masterRecordLocalFinalized){
                notify('No completed local RECORD MASTER take is available to save');
                return;
            }
            error='';
            try{
                const reply=await rpc({operation:'masterRecord',action:'save',choose:true});
                if(!reply.ok)throw Error(reply.error||'RECORD MASTER save was not accepted');
            }catch(e){notify(e.message);}
            refresh();
        };
        for(const exportButton of [exportMasterBtn,exportInputBtn,exportAllBtn])
            if(exportButton)exportButton.addEventListener('click',exportMasterTake);
        monitor.addEventListener('change', () => setParameter('inputMonitor',monitor.checked?1:0));
        autoPlay.addEventListener('change',()=>setParameter('autoPlayAfterRecord',autoPlay.checked?1:0));
        const releaseStutter=track=>{if(snapshot)rpc({operation:'releaseStutter',track,generation:snapshot.generation}).catch(e=>notify(e.message));};
        const chooseLoad=async track=>{
            const t=snapshot?.tracks[track];
            if(!enabled()||!t||t.state!=='empty'||t.length||snapshot.loadBusy)return;
            error='';
            try {
                const reply=await rpc({operation:'chooseLoopFile',track,generation:snapshot.generation,clearEpoch:t.clearEpoch});
                if(!reply.ok)throw Error(reply.error||'WAV load unavailable');
            } catch(e) {notify(e.message);}
        };
        const exportLoop=(track,format='pcm16')=>{
            const t=snapshot?.tracks[track];if(!enabled()||!t?.length||!t.waveformId)return;
            const filename=window.AionExportName(rows[track]?.name.value??t.name,track,Date.now());
            scheduler.enqueue(()=>{
                const current=snapshot.tracks[track];
                if(current.state==='finalizing')return window.AionCommandQueue.wait;
                if(!current.length||!current.waveformId)return null;
                const command={action:'exportLoop',track,generation:snapshot.generation,waveformId:current.waveformId,filename};
                if(format==='float32')command.format='float32';
                return command;
            },{track});
        };
        const stutter=new window.AionStutter({
            start:(track,valid)=>{const generation=snapshot?.generation,clearEpoch=snapshot?.tracks[track]?.clearEpoch;
                scheduler.enqueue(()=>valid()&&snapshot.generation===generation&&snapshot.tracks[track].clearEpoch===clearEpoch&&snapshot.tracks[track].state==='playing'?{action:'stutterStart',track,value:0}:null,{track});},
            stop:releaseStutter
        });
        window.addEventListener('pointerup',e=>stutter.release(`stutter:${e.pointerId}`));
        window.addEventListener('pointercancel',e=>stutter.release(`stutter:${e.pointerId}`));
        window.addEventListener('blur',()=>{stutter.cancel();releaseStutter(20);});
        const releaseCapturedPointer=main=>{
            const pointer=main._capturedPointer;
            if(pointer===undefined)return;
            delete main._capturedPointer;
            try{main.releasePointerCapture?.(pointer);}catch{}
        };
        const releaseCapturedPointers=()=>rows.forEach(r=>releaseCapturedPointer(r.main));
        const stopDrones=()=>{try{const reply=rpc({operation:'drone',action:'stopAll',id:0});if(reply&&reply.catch)reply.catch(()=>{});}catch{}};
        const stopSession=()=>{mergeNotice.cancel();stutter.cancel();keyboard.cancel();releaseCapturedPointers();stopDrones();scheduler.enqueue(()=>({action:'stopAll',track:0,value:0}),{stop:true});};
        stopAll.addEventListener('click', stopSession);
        globalUndo.title='Undo Last Action';globalRedo.title='Redo Last Action';
        globalUndo.addEventListener('click',()=>restoreHistory(false));
        globalRedo.addEventListener('click',()=>restoreHistory(true));
        const clearSession=()=>{if(enabled()&&window.confirm('Clear ALL loops and master recordings?')){stutter.cancel();keyboard.cancel();releaseCapturedPointers();scheduler.reset();command('clearAll',0);}};
        clearAll.addEventListener('click',clearSession);
        const mainAction=id=>{
            selected=id;
            const requestedMode=mode;
            scheduler.enqueue(()=>{
                const t=snapshot.tracks[id];
                if(t.state==='finalizing')return window.AionCommandQueue.wait;
                const owner=snapshot.tracks.findIndex(t=>['armed','recording','overdubbing','substituting','multiplying','finalizing'].includes(t.state));
                if(t.state==='empty'&&owner>=0&&owner!==id) {
                    if(snapshot.tracks[owner].state==='finalizing')return null;
                    return {action:'finish',track:owner,value:0};
                }
                return {action:t.state==='playing'?(requestedMode==='normal'?'stop':requestedMode):actionFor(t),track:id,value:0};
            },{track:id});
        };
        const keyboard = new window.AionPerformance({
            track:id=>snapshot?.tracks[id],
            canDelete:id=>snapshot?.tracks[id]?.state==='stopping'||(snapshot?.tracks[id]?.state==='playing'&&mode==='normal'),
            action:id=>mainAction(id),
            hold:(id,initialState,valid)=>scheduler.enqueue(()=>{if(!valid())return null;const action=window.AionPerformance.holdAction(initialState,snapshot.tracks[id].state);return action?{action,track:id,value:0}:null;},{track:id}),
            erase:(id,initialState,valid)=>{
                if(!valid()||!window.AionPerformance.deleteAction(initialState,snapshot.tracks[id].state))return;
                scheduler.enqueue(()=>{
                    if(!valid())return null;
                    const action=window.AionPerformance.deleteAction(initialState,snapshot.tracks[id].state);
                    if(!action)return null;
                    // Once deletion commits, no older hold may touch a replacement take.
                    keyboard.cancelTrack(id);
                    return {action,track:id,value:0};
                },{track:id,clearTrack:true});
            },
            mode:next=>{mode=mode===next?'normal':next;midi.mode(['normal','overdub','substitute'].indexOf(mode));refresh();},
            sus:()=>midi.sus(),
            history:redo=>restoreHistory(redo),
            multiply:()=>multiply(selected),
            metronome:toggleMetronome,
            masterRecord:toggleMasterRecord,
            clearAll:clearSession,
            stop:stopSession,retrigger:()=>command('retrigger',selected),halfSpeed:()=>halfSpeed(selected)
        });
        document.addEventListener('keydown',e=>keyboard.down(e));
        document.addEventListener('keyup',e=>keyboard.up(e));
        window.addEventListener('blur',()=>{
            keyboard.cancel();
            releaseCapturedPointers();
            refresh();
        });
        function createRows(s) {
            const markup=window.AionLoopMarkup(s,mode), container=document.getElementById('loopContainer');
            container.replaceChildren();
            for(let i=0;i<markup.length;++i) {
                const wrapper=document.createElement('div');wrapper.id=`loop-wrapper-${i}`;
                const row=document.createElement('div');row.id=`loop-${i}`;row.className='loop empty';row.innerHTML=markup[i];
                stripHandlers(row);
                row.querySelectorAll('button,input,select,textarea').forEach(e => {e.disabled=true;e.title='Unavailable in this preview';});
                signalChain.bindRow(row,i);
                fullPreset.bindRow(row,i);
                equalizer.bindRow(row,i);
                compressor.bindRow(row,i);
                drive.bindRow(row,i);
                arp.bindRow(row,i);
                delay.bindRow(row,i);
                reverb.bindRow(row,i);
                dusk.bindRow(row,i);
            zigz.bindRow(row,i);
            griz.bindRow(row,i);
                const bind=(element,callback,event='click') => {element.dataset.nativeControl='true';element.title=element.getAttribute('aria-label')||element.textContent.trim();element.addEventListener(event,callback);return element;};
                // Original header background/state text is also a short-action target.
                // Nested controls and the waveform keep their own actions; main clicks
                // are handled below, so bubbling must never trigger a second command.
                row.querySelector('.loop-header').addEventListener('click',e=>{
                    if(enabled()&&!e.target.closest('button,input,select,label,textarea,a,canvas'))mainAction(i);
                });
                const name=bind(row.querySelector('.track-name'),e=>{
                    e.stopPropagation();const value=e.target.value;
                    // Keep typing after DEL ordered after the audio owner's clear ack.
                    scheduler.enqueue(()=>({action:'renameLoop',track:i,name:value}),{track:i,key:`name:${i}`,metadata:true});
                },'input');
                name.addEventListener('keydown',e=>{if(e.key==='Enter')name.blur();e.stopPropagation();});
                name.addEventListener('click',e=>e.stopPropagation());
                const main=bind(row.querySelector(`#loop-action-${i}`),e=>{if(e.detail===0)mainAction(i);});
                main.addEventListener('pointerdown',e=>{
                    if(e.button!==0||e.isPrimary===false)return;
                    e.preventDefault();selected=i;
                    main._capturedPointer=e.pointerId;
                    try{main.setPointerCapture(e.pointerId);}catch{}
                    keyboard.press(i,`pointer:${e.pointerId}`);
                });
                const releasePointer=(e,cancel=false)=>{
                    if(e.isPrimary===false||main._capturedPointer!==e.pointerId)return;
                    delete main._capturedPointer;
                    keyboard.release(`pointer:${e.pointerId}`,cancel);
                };
                main.addEventListener('pointerup',e=>releasePointer(e));
                for(const event of ['pointercancel','lostpointercapture'])main.addEventListener(event,e=>releasePointer(e,true));
                // Without pointer capture (or when the pointer is released outside
                // the button) the window still receives the matching primary event.
                window.addEventListener('pointerup',e=>releasePointer(e));
                for(const event of ['pointercancel','lostpointercapture'])window.addEventListener(event,e=>releasePointer(e,true));
                const volume=bind(row.querySelector(`#loop-vol-slider-${i}`),e=>queueControl('volume',i,Number(e.target.value)),'input');
                const feedback=bind(row.querySelector(`#loop-fbk-slider-${i}`),e=>queueControl('feedback',i,Number(e.target.value)),'input');
                const pan=bind(row.querySelector(`#loop-pan-slider-${i}`),e=>queueControl('pan',i,Number(e.target.value)),'input');
                const volumeMidi=new window.AionMidiSliderEdit(volume),panMidi=new window.AionMidiSliderEdit(pan);
                const start=bind(row.querySelector(`#loop-start-slider-${i}`),e=>queueControl('startDelay',i,Number(e.target.value)),'input');
                start.addEventListener('change',e=>{e.stopPropagation();command('applyStart',i);});
                const quantize=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='Q'),()=>command('quantizeStart',i));
                quantize.title='Quantize Start to 16th Note';
                for(const direction of [-1,1]){
                    const nudge=bind(row.querySelector(`[aria-label="Nudge loop start ${direction<0?'left':'right'}"]`),()=>command('nudgeStart',i,direction));
                    nudge.title=`Nudge ${direction<0?'Left':'Right'} (1/64)`;
                }
                const speed=bind(row.querySelector(`#loop-speed-slider-${i}`),e=>queueControl('speed',i,Number(e.target.value)),'input');
                const half=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='1/2'),()=>halfSpeed(i));
                const reset=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='1x'),()=>queueControl('speed',i,1));
                speed.addEventListener('dblclick',()=>queueControl('speed',i,1));
                const mute=bind([...row.querySelectorAll('button')].find(e=>['MUTE','UNM'].includes(e.textContent.trim())),()=>scheduler.enqueue(()=>({action:'mute',track:i,value:snapshot.tracks[i].muted?0:1}),{track:i}));
                bind(row.querySelector('.loop-track-delete'),()=>{stutter.cancelTrack(i);keyboard.cancelTrack(i);releaseCapturedPointer(main);command('clear',i);});
                const solo=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='SOLO'),()=>command('solo',i));
                const retrigger=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='RTRG'),()=>command('retrigger',i));
                const stut=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='STUT'),e=>{e.preventDefault();e.stopPropagation();});
                stut.title='Stutter: hold during playback, release to resume';
                stut.addEventListener('pointerdown',e=>{if(e.button!==0||e.isPrimary===false)return;e.preventDefault();e.stopPropagation();selected=i;stutter.press(i,`stutter:${e.pointerId}`);});
                stut.addEventListener('lostpointercapture',e=>stutter.release(`stutter:${e.pointerId}`));
                const undo=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='UNDO'),()=>restoreHistory(false,i));
                const redo=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='REDO'),()=>restoreHistory(true,i));
                const reverse=bind(row.querySelector(`#loop-${i}-reverse`),()=>scheduler.enqueue(()=>({action:'reverse',track:i,value:snapshot.tracks[i].reverse?0:1}),{track:i}),'change');
                const mult=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='MULT'),()=>multiply(i));
                mult.title='Multiply [\\] — press to capture, press again to extend. No input = double.';
                const normalize=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='NORM'),()=>command('normalize',i));
                // Compact native import control. Kept out of the unchanged
                // reference markup so its copied method identity stays intact.
                const loadButton=document.createElement('button');
                loadButton.type='button';loadButton.className='small loop-load-button';loadButton.textContent='LOAD';
                loadButton.title='Load a 16-/24-bit PCM or 32-bit IEEE float WAV into this empty loop';loadButton.setAttribute('aria-label',`Loop ${i+1}: load WAV`);
                const deleteButton=row.querySelector('.loop-track-delete');
                deleteButton.parentElement.insertBefore(loadButton,deleteButton);
                bind(loadButton,()=>chooseLoad(i));loadButton.disabled=true;
                const mergeSource=bind(row.querySelector(`#merge-src-${i}`),()=>{},'change');
                const mergeGo=bind([...row.querySelectorAll('button')].find(e=>e.textContent.trim()==='GO'),()=>merge(i,mergeSource.value));
                mergeGo.title='Merge selected source into this loop';
                feedback.addEventListener('dblclick',()=>queueControl('feedback',i,0.8));
                row.addEventListener('pointerdown',()=>{selected=i;});
                const canvas=row.querySelector('canvas');canvas.title='Click: export PCM16 WAV. Shift+click: export 32-bit float WAV.';
                canvas.addEventListener('click',e=>{e.stopPropagation();exportLoop(i,e.shiftKey?'float32':'pcm16');});
                rows.push({row,main,name,volume,feedback,pan,volumeMidi,panMidi,start,quantize,speed,half,reset,mute,solo,retrigger,stut,normalize,load:loadButton,mergeSource,mergeGo,mult,reverse,undo,redo,canvas,vu:row.querySelector(`#loop-ascii-vu-${i}`)});wrapper.append(row);container.append(wrapper);
            }
        }
        function liveDroneId(d){return Number.isInteger(d?.id)?d.id:0;}
        function liveSamplerId(s,index){return Number.isInteger(s?.id)?s.id:index;}
        function liveMixerInventorySignature(s){
            const drones=(Array.isArray(s?.drones)?s.drones:[]).map(d=>liveDroneId(d));
            const samplers=(Array.isArray(s?.samplers)?s.samplers:[]).map((sampler,index)=>liveSamplerId(sampler,index));
            return `${drones.join(',')}|${samplers.join(',')}`;
        }
        function bindLiveDroneStrip(id){
            const volume=document.getElementById(`live_mm_slider_d_${id}`);
            if(!volume)return null;
            const strip=volume.closest('.live-mixer-fader').parentElement;
            const label=document.getElementById(`live_mm_d_v_${id}`);
            const mute=document.getElementById(`live_mm_mute_d_${id}`);
            const solo=document.getElementById(`live_mm_solo_d_${id}`);
            const meter=document.getElementById(`live_mm_vu_d_${id}`);
            // Native drone Level supports 0..2; the copied reference strip caps
            // its slider at 1.0. Keep native values representable in LIVE.
            volume.max='2';
            const edit=new window.AionMidiSliderEdit(volume);
            volume.addEventListener('input',e=>{
                const value=Number(e.target.value);
                if(label)label.textContent=value.toFixed(2);
                droneUi.setVolume(id,value);
            });
            strip.addEventListener('wheel',e=>{
                e.preventDefault();if(!enabled())return;
                const value=Math.max(0,Math.min(2,Number(volume.value)+(e.deltaY<0?0.05:-0.05)));
                volume.value=value;if(label)label.textContent=value.toFixed(2);
                droneUi.setVolume(id,value);
            });
            if(mute){
                mute.setAttribute('aria-label',`Drone ${id+1} mute`);
                mute.addEventListener('click',()=>droneUi.toggleMute(id));
            }
            if(solo){
                solo.disabled=!enabled();
                solo.setAttribute('aria-label',`Drone ${id+1} solo`);
                solo.addEventListener('click',()=>droneUi.toggleSolo(id));
            }
            if(meter){
                meter.setAttribute('aria-disabled','true');
                meter.title='Drone output metering is not available in the native build';
                meter.setAttribute('aria-label',`Drone ${id+1} output level is not available in the native build`);
            }
            const entry={id,strip,volume,edit,label,mute,solo,meter};
            liveDroneStrips.set(id,entry);
            return entry;
        }
        function bindLiveSamplerStrip(id){
            const volume=document.getElementById(`live_mm_slider_s_${id}`);
            if(!volume)return null;
            const strip=volume.closest('.live-mixer-fader').parentElement;
            const label=document.getElementById(`live_mm_s_v_${id}`);
            const mute=document.getElementById(`live_mm_mute_s_${id}`);
            const solo=document.getElementById(`live_mm_solo_s_${id}`);
            const meter=document.getElementById(`live_mm_vu_s_${id}`);
            const edit=new window.AionMidiSliderEdit(volume);
            volume.addEventListener('input',e=>{
                const value=Number(e.target.value);
                if(label)label.textContent=value.toFixed(2);
                samplerUi.setVolume(id,value);
            });
            strip.addEventListener('wheel',e=>{
                e.preventDefault();if(!enabled())return;
                const value=Math.max(0,Math.min(2,Number(volume.value)+(e.deltaY<0?0.05:-0.05)));
                volume.value=value;if(label)label.textContent=value.toFixed(2);
                samplerUi.setVolume(id,value);
            });
            if(mute){
                mute.setAttribute('aria-label',`Sampler ${id+1} mute`);
                mute.addEventListener('click',()=>samplerUi.toggleMute(id));
            }
            if(solo){
                solo.setAttribute('aria-label',`Sampler ${id+1} solo`);
                solo.addEventListener('click',()=>samplerUi.toggleSolo(id));
            }
            if(meter){
                meter.setAttribute('aria-disabled','true');
                meter.title='Sampler output metering is not available in the native build';
                meter.setAttribute('aria-label',`Sampler ${id+1} output level is not available in the native build`);
            }
            const entry={id,strip,volume,edit,label,mute,solo,meter};
            liveSamplerStrips.set(id,entry);
            return entry;
        }
        function syncLiveMixerInventory(s){
            const key=liveMixerInventorySignature(s);
            if(key===liveMixerInventoryKey)return;
            const container=document.getElementById('live-mastermix-container');
            const consoleElement=container?.querySelector('.live-mixer-console');
            if(!consoleElement)return;
            const template=document.createElement('div');
            template.innerHTML=window.AionLiveMixerMarkup(s);
            stripHandlers(template);
            const templateConsole=template.querySelector('.live-mixer-console');
            const fresh=[],freshByKey=new Map();
            for(const node of [...(templateConsole?.children||[])]){
                const slider=node.querySelector?.('input[type=range][id^="live_mm_slider_d_"],input[type=range][id^="live_mm_slider_s_"]');
                if(!slider)continue;
                const match=/^live_mm_slider_([ds])_(\d+)$/.exec(slider.id||'');
                if(!match)continue;
                const item={key:`${match[1]}:${match[2]}`,kind:match[1],id:Number(match[2]),node};
                fresh.push(item);freshByKey.set(item.key,item);
            }
            for(const [id,entry] of [...liveDroneStrips]){
                if(!freshByKey.has(`d:${id}`)){entry.edit?.destroy?.();entry.strip.remove();liveDroneStrips.delete(id);}
            }
            for(const [id,entry] of [...liveSamplerStrips]){
                if(!freshByKey.has(`s:${id}`)){entry.edit?.destroy?.();entry.strip.remove();liveSamplerStrips.delete(id);}
            }
            const anchor=(liveMixerRows.length?liveMixerRows[liveMixerRows.length-1].strip:null)
                ||liveInputRow?.strip||liveMasterRow?.strip||null;
            const parent=anchor?.parentElement||consoleElement;
            let previous=anchor;
            for(const item of fresh){
                let entry=item.kind==='d'?liveDroneStrips.get(item.id):liveSamplerStrips.get(item.id);
                if(!entry){
                    const node=item.node;
                    parent.insertBefore(node,previous?previous.nextSibling:parent.firstChild);
                    entry=item.kind==='d'?bindLiveDroneStrip(item.id):bindLiveSamplerStrip(item.id);
                    if(!entry)continue;
                }else{
                    const expected=previous?previous.nextElementSibling:parent.firstElementChild;
                    if(entry.strip.parentElement!==parent||entry.strip!==expected)
                        parent.insertBefore(entry.strip,previous?previous.nextSibling:parent.firstChild);
                }
                previous=entry.strip;
            }
            liveMixerInventoryKey=key;
        }
        function createLiveMixer(s) {
            const container=document.getElementById('live-mastermix-container');
            // Original master + InputId 0 strips use the existing masterGain
            // parameter and InputMixer router commands; drones/samplers share
            // their accepted native source requests and truthful unavailable fields.
            if(liveMixerBuilt||!container)return;
            liveMixerBuilt=true;
            container.innerHTML=window.AionLiveMixerMarkup(s);stripHandlers(container);
            const bind=(element,type,handler)=>{element.addEventListener(type,handler);return element;};
            const masterVolume=document.getElementById('live_mm_slider_master_vol');
            if(masterVolume){
                const strip=masterVolume.closest('.live-mixer-fader').parentElement;
                const label=document.getElementById('live_mm_master_v');
                const meter=document.getElementById('live_mm_vu_master');
                bind(masterVolume,'input',e=>{const value=Number(e.target.value);if(label)label.textContent=value.toFixed(2);setParameter('masterGain',value);});
                bind(strip,'wheel',e=>{
                    e.preventDefault();if(!enabled())return;
                    const value=Math.max(0,Math.min(2,Number(masterVolume.value)+(e.deltaY<0?0.05:-0.05)));
                    masterVolume.value=value;if(label)label.textContent=value.toFixed(2);setParameter('masterGain',value);
                });
                if(meter){meter.removeAttribute('aria-disabled');meter.title='RMS / held sample peak · dBFS (pre-limiter performed M-tap mix after faders/pan/mute and master gain; excludes monitor/click)';meter.setAttribute('aria-label','Master pre-limiter performed mix level');}
                liveMasterRow={strip,volume:masterVolume,label,meter};
            }
            const inputVolume=document.getElementById('live_mm_slider_in_0');
            if(inputVolume){
                const strip=inputVolume.closest('.live-mixer-fader').parentElement;
                const label=strip.querySelector('label');
                const meter=document.getElementById('live_mm_vu_in_0');
                const mute=document.getElementById('live_mm_mute_in_0');
                if(label)label.textContent='INPUT 0';
                inputVolume.setAttribute('aria-label','Input 0 volume');
                inputVolume.title='Input 0 fader (post-FX, before pan/mute)';
                bind(inputVolume,'input',e=>{
                    const value=Number(e.target.value);
                    const valueLabel=document.getElementById('live_mm_in_v_0');
                    if(valueLabel)valueLabel.textContent=value.toFixed(2);
                    sendMixer({fader:value});
                });
                bind(strip,'wheel',e=>{
                    e.preventDefault();if(!enabled())return;
                    const value=Math.max(0,Math.min(2,Number(inputVolume.value)+(e.deltaY<0?0.05:-0.05)));
                    inputVolume.value=value;
                    const valueLabel=document.getElementById('live_mm_in_v_0');
                    if(valueLabel)valueLabel.textContent=value.toFixed(2);
                    sendMixer({fader:value});
                });
                if(mute){
                    bind(mute,'click',()=>{const current=snapshot?.mixer?.inputs?.[0];if(current)sendMixer({mute:!current.mute});});
                    mute.title='Input 0 mute (performed mix)';mute.setAttribute('aria-label','Input 0 mute');
                }
                if(meter){meter.removeAttribute('aria-disabled');meter.title='RMS / held sample peak · dBFS (input post-FX/fader/pan, before mute/solo)';meter.setAttribute('aria-label','Input 0 capture level');}
                liveInputRow={strip,volume:inputVolume,label:document.getElementById('live_mm_in_v_0'),mute,meter};
            }
            for(let i=0;i<s.tracks.length;++i){
                const volume=document.getElementById(`live_mm_slider_l_${i}`);
                const strip=volume.closest('.live-mixer-fader').parentElement;
                bind(volume,'input',e=>queueControl('volume',i,Number(e.target.value)));
                const edit=new window.AionMidiSliderEdit(volume);
                const mute=bind(document.getElementById(`live_mm_mute_l_${i}`),'click',()=>scheduler.enqueue(()=>({action:'mute',track:i,value:snapshot.tracks[i].muted?0:1}),{track:i}));
                const solo=bind(document.getElementById(`live_mm_solo_l_${i}`),'click',()=>command('solo',i));
                // Retain the original strip wheel step, after the global input
                // wheel guard has had its opportunity to block non-Shift input.
                bind(strip,'wheel',e=>{e.preventDefault();if(!enabled())return;volume.value=Math.max(0,Math.min(2,Number(volume.value)+(e.deltaY<0?0.05:-0.05)));queueControl('volume',i,Number(volume.value));});
                strip.addEventListener('pointerdown',()=>{selected=i;});
                const meter=document.getElementById(`live_mm_vu_l_${i}`);
                meter.removeAttribute('aria-disabled');
                meter.title='RMS / held sample peak · dBFS (stereo loop output after gain/pan, before MASTER)';
                liveMixerRows.push({strip,volume,edit,mute,solo,meter,label:strip.querySelector('label'),value:document.getElementById(`live_mm_l_v_${i}`)});
            }
            for(const d of (Array.isArray(s?.drones)?s.drones:[]))bindLiveDroneStrip(liveDroneId(d));
            for(const [index,sampler] of (Array.isArray(s?.samplers)?s.samplers:[]).entries())
                bindLiveSamplerStrip(liveSamplerId(sampler,index));
            liveMixerInventoryKey=liveMixerInventorySignature(s);
        }
        function createLiveDroneCard(d){
            const holder=document.createElement('div');
            holder.innerHTML=window.AionLiveDroneMarkup(d);
            const root=holder.firstElementChild,id=liveDroneId(d);
            const header=root.querySelector('.loop-header');
            header.addEventListener('click',event=>{
                if(event.target?.closest?.('input,select,button,textarea,a,label,canvas'))return;
                droneUi.togglePlay(id);
            });
            return {id,root,header,strong:root.querySelector('strong'),name:root.querySelector('.loop-header span:not(.live-state-text)'),state:root.querySelector('.live-state-text')};
        }
        function syncLiveDroneCards(s){
            const container=document.getElementById('live-drones-container');
            if(!container)return;
            const list=Array.isArray(s?.drones)?s.drones:[];
            const ids=new Set(list.map(d=>liveDroneId(d)));
            for(const [id,entry] of [...liveDroneRows]){
                if(!ids.has(id)){entry.root.remove();liveDroneRows.delete(id);}
            }
            let previous=null;
            for(const d of list){
                const id=liveDroneId(d);
                let entry=liveDroneRows.get(id);
                if(!entry){entry=createLiveDroneCard(d);liveDroneRows.set(id,entry);}
                const expected=previous?previous.nextElementSibling:container.firstElementChild;
                if(entry.root.parentElement!==container||entry.root!==expected)
                    container.insertBefore(entry.root,previous?previous.nextSibling:container.firstChild);
                previous=entry.root;
            }
        }
        function refreshLiveDrones(s){
            for(const d of (Array.isArray(s?.drones)?s.drones:[])){
                const entry=liveDroneRows.get(liveDroneId(d));if(!entry)continue;
                const info=window.AionLiveDroneState(d);
                entry.root.style.borderColor=info.color;
                entry.root.dataset.state=info.stateKey;
                entry.header.style.borderBottomColor=info.color;
                entry.state.textContent=info.label;
                entry.state.style.color=info.color;
                entry.strong.style.color=info.color;
                entry.name.style.color=info.color;
                entry.name.textContent=d.name||`Drone ${liveDroneId(d)+1}`;
                droneUi.renderLinks(d,entry.root);
            }
        }
        function createLiveSamplerCard(sampler,index){
            const holder=document.createElement('div');
            holder.innerHTML=window.AionLiveSamplerMarkup(sampler,index);
            const root=holder.firstElementChild,id=liveSamplerId(sampler,index);
            const header=root.querySelector('.loop-header');
            header.addEventListener('click',event=>{
                if(event.target?.closest?.('input,select,button,textarea,a,label,canvas'))return;
                samplerUi.togglePlay(id);
            });
            return {id,root,header,strong:root.querySelector('strong'),name:root.querySelector('.loop-header span:not(.live-state-text)'),state:root.querySelector('.live-state-text')};
        }
        function syncLiveSamplerCards(s){
            const container=document.getElementById('live-samplers-container');
            if(!container)return;
            const list=Array.isArray(s?.samplers)?s.samplers:[];
            const ids=new Set(list.map((sampler,index)=>liveSamplerId(sampler,index)));
            for(const [id,entry] of [...liveSamplerRows]){
                if(!ids.has(id)){entry.root.remove();liveSamplerRows.delete(id);}
            }
            let previous=null;
            for(const [index,sampler] of list.entries()){
                const id=liveSamplerId(sampler,index);
                let entry=liveSamplerRows.get(id);
                if(!entry){entry=createLiveSamplerCard(sampler,index);liveSamplerRows.set(id,entry);}
                const expected=previous?previous.nextElementSibling:container.firstElementChild;
                if(entry.root.parentElement!==container||entry.root!==expected)
                    container.insertBefore(entry.root,previous?previous.nextSibling:container.firstChild);
                previous=entry.root;
            }
        }
        function refreshLiveSamplers(s){
            for(const [index,sampler] of (Array.isArray(s?.samplers)?s.samplers:[]).entries()){
                const id=liveSamplerId(sampler,index),entry=liveSamplerRows.get(id);if(!entry)continue;
                const meta=window.AionSamplerMeta(sampler);
                const stateName=typeof sampler?.state==='string'?sampler.state:meta.state;
                entry.root.dataset.state=stateName;
                entry.root.style.borderColor=meta.color;
                entry.header.style.borderBottomColor=meta.color;
                entry.state.textContent=`[${meta.label}]`;
                entry.state.style.color=meta.color;
                entry.strong.style.color=meta.color;
                entry.name.style.color=meta.color;
                entry.name.textContent=sampler.name||`Sampler ${id+1}`;
            }
        }
        function refreshLiveDroneStrips(s,active){
            for(const d of (Array.isArray(s?.drones)?s.drones:[])){
                const id=liveDroneId(d),entry=liveDroneStrips.get(id);if(!entry)continue;
                const volume=Number.isFinite(Number(d?.params?.volume))?Number(d.params.volume):0;
                const held=entry.edit&&(entry.edit.pointers.size||entry.edit.keys.size||document.activeElement===entry.volume);
                entry.edit?.update(volume,false);
                if(entry.label)entry.label.textContent=(held?Number(entry.volume.value):volume).toFixed(2);
                entry.volume.max='2';
                entry.volume.disabled=!active;
                if(entry.mute){
                    entry.mute.disabled=!active;
                    entry.mute.style.background=d.muted?'#f00':'#222';
                    entry.mute.style.color=d.muted?'#000':'#fff';
                    entry.mute.setAttribute('aria-pressed',String(!!d.muted));
                }
                if(entry.solo){
                    entry.solo.disabled=!active;
                    entry.solo.style.background=d.solo?'#ff0':'#222';
                    entry.solo.style.color=d.solo?'#000':'#fff';
                    entry.solo.setAttribute('aria-pressed',String(!!d.solo));
                }
            }
        }
        function refreshLiveSamplerStrips(s,active){
            const byId=new Map((Array.isArray(s?.samplers)?s.samplers:[]).map((sampler,index)=>[liveSamplerId(sampler,index),sampler]));
            for(const [id,entry] of liveSamplerStrips){
                const sampler=byId.get(id);if(!sampler)continue;
                const volume=Number.isFinite(Number(sampler.volume))?Number(sampler.volume):0;
                const held=entry.edit&&(entry.edit.pointers.size||entry.edit.keys.size||document.activeElement===entry.volume);
                entry.edit?.update(volume,false);
                if(entry.label)entry.label.textContent=(held?Number(entry.volume.value):volume).toFixed(2);
                const color=sampler.hasClip?'#08f':'#444';
                if(entry.label)entry.label.style.color=color;
                entry.strip.style.borderTopColor=color;
                entry.volume.disabled=!active;
                if(entry.mute){
                    entry.mute.disabled=!active;
                    entry.mute.style.background=sampler.muted?'#f00':'#222';
                    entry.mute.style.color=sampler.muted?'#000':'#fff';
                    entry.mute.setAttribute('aria-pressed',String(!!sampler.muted));
                }
                if(entry.solo){
                    entry.solo.disabled=!active;
                    entry.solo.style.background=sampler.solo?'#ff0':'#222';
                    entry.solo.style.color=sampler.solo?'#000':'#fff';
                    entry.solo.setAttribute('aria-pressed',String(!!sampler.solo));
                }
            }
        }
        function createLiveRows(s) {
            createLiveMixer(s);
            syncLiveDroneCards(s);
            syncLiveSamplerCards(s);
            const container=document.getElementById('live-loops-container');liveRows.length=0;
            // Blank-name original markup avoids interpreting session names as HTML;
            // the original updater's text value is applied before the next paint.
            container.innerHTML=window.AionLiveLoopMarkup(s).join('');stripHandlers(container);
            for(let i=0;i<s.tracks.length;++i){
                const row=document.getElementById(`live-loop-${i}`),header=row.querySelector('.loop-header');
                row.querySelectorAll('input').forEach(e=>{e.disabled=true;e.title='Unavailable in this preview';});
                signalChain.bindRow(row,i);
                equalizer.bindRow(row,i);
                compressor.bindRow(row,i);
                drive.bindRow(row,i);
                arp.bindRow(row,i);
                delay.bindRow(row,i);
                reverb.bindRow(row,i);
                dusk.bindRow(row,i);
            zigz.bindRow(row,i);
            griz.bindRow(row,i);
                header.addEventListener('click',()=>{if(enabled())mainAction(i);});
                row.addEventListener('pointerdown',()=>{selected=i;});
                const reverse=row.querySelector(`#live-loop-${i}-reverse`);
                reverse.addEventListener('change',()=>scheduler.enqueue(()=>({action:'reverse',track:i,value:snapshot.tracks[i].reverse?0:1}),{track:i}));
                liveRows.push({row,header,reverse,text:row.querySelector('.live-state-text'),number:row.querySelector('strong'),name:row.querySelector('.loop-header span:not(.live-state-text)')});
            }
        }
        function refresh() {
            if(!snapshot)return;
            equalizer.update();
            compressor.update();
            drive.update();
            arp.update();
            delay.update();
            reverb.update();dusk.update();zigz.update();griz.update();
            signalChain.update();
            afx.update();
            fullPreset.update();
            droneUi.refresh();
            samplerUi.refresh();
            const active=enabled();
            syncInputFxPresetOptions(snapshot.mixer?.presets,active);
            if(document.activeElement!==master)master.value=snapshot.masterGain;
            if(document.activeElement!==monitor)monitor.checked=snapshot.inputMonitor;
            output.querySelector('#native-master-value').textContent=snapshot.masterGain===0?'MUTED':snapshot.masterGain.toFixed(2);
            {
                const strip=snapshot.mixer?.inputs?.[0];
                if(strip){
                    if(document.activeElement!==inputSource)inputSource.value=strip.sourceMode;
                    if(document.activeElement!==inputLoopTap)inputLoopTap.value=strip.loopCaptureTap;
                    inputTrimMidi.update(strip.trim,!!snapshot.midi?.bindings[179]);inputTrimValue.textContent=Number(inputTrim.value).toFixed(2);
                    inputFaderMidi.update(strip.fader,!!snapshot.midi?.bindings[180]);inputFaderValue.textContent=Number(inputFader.value).toFixed(2);
                    inputPanMidi.update(strip.pan,!!snapshot.midi?.bindings[181]);inputPanValue.textContent=Number(inputPan.value).toFixed(1);
                    syncInputFxStrip(active);
                    renderInputFxPanels(active);
                    inputMute.setAttribute('aria-pressed',String(!!strip.mute));
                    inputMute.style.background=strip.mute?'#f00':'#222';inputMute.style.color=strip.mute?'#000':'#fff';
                    inputSolo.setAttribute('aria-pressed',String(!!strip.solo));
                    inputSolo.style.background=strip.solo?'#ff0':'#222';inputSolo.style.color=strip.solo?'#000':'#fff';
                }
                if(snapshot.mixer&&document.activeElement!==monitorLevel){
                    monitorLevel.value=snapshot.mixer.monitorLevel;
                    monitorLevelValue.textContent=Number(snapshot.mixer.monitorLevel).toFixed(2);
                }
                const meterDb=value=>value>0?`${(20*Math.log10(value)).toFixed(1)} dBFS`:'-inf dBFS';
                const peakOf=m=>Number(m?.peak??Math.max(Number(m?.peakLeft||0),Number(m?.peakRight||0)))||0;
                const inputMeter=snapshot.inputMeter||{};
                inputMeterLine.textContent=`INPUT METER | ${meterDb(peakOf(inputMeter))}${inputMeter.clipped?' | CLIP':''}`;
                const recordState=snapshot.masterRecordState||'idle';
                const masterRecording=recordState==='recording'||recordState==='starting'||recordState==='stopping';
                const inputUnmonitoredButRecorded=!snapshot.inputMonitor&&!strip?.mute;
                inputCaptureIndicator.textContent=masterRecording
                    ?(inputUnmonitoredButRecorded
                        ?'CAPTURE [MASTER TAKE] | capturing unmonitored input'
                        :'CAPTURE [MASTER TAKE] | capturing performed mix')
                    :'';
                inputCaptureIndicator.hidden=!masterRecording;
                inputCaptureWarning.textContent=inputUnmonitoredButRecorded
                    ?(masterRecording
                        ?'WARNING: INPUT UNMONITORED BUT RECORDED: active master take includes this non-muted input while monitor is off'
                        :'WARNING: INPUT UNMONITORED BUT RECORDED: non-muted input contributes to M while monitor is off')
                    :'';
                inputCaptureWarning.hidden=!inputUnmonitoredButRecorded;
            }
            {
                const state=snapshot.masterRecordState||'idle';
                const recording=state==='recording'||state==='starting'||state==='stopping';
                const choosing=state==='choosing';
                const saving=!!snapshot.masterRecordSaveBusy;
                if(masterRecBtn){
                    masterRecBtn.disabled=!active||choosing||saving;
                    masterRecBtn.setAttribute('aria-pressed',String(recording));
                    masterRecBtn.title=choosing
                        ?'Choose a master recording destination in the native dialog'
                        :saving
                        ?'Saving the completed master take to the chosen destination; the local take stays kept'
                        :recording
                        ?'Stop and finalize the current unmastered master take, input 0, loop, drone and sampler stems'
                        :'Record the performed input+loop mix plus input 0, loop track, active drone and active sampler DRY/WET stems (drones and samplers also include the performed mix), excluding metronome/count-in, as unmastered float32 WAVs; starts immediately into local take storage and save/export chooses the destination later';
                }
                if(masterRecTimeDisplay){
                    const seconds=Math.max(0,Number(snapshot.masterRecordSeconds)||0);
                    const minutes=Math.floor(seconds/60),remainder=Math.floor(seconds%60);
                    masterRecTimeDisplay.textContent=`${String(minutes).padStart(2,'0')}:${String(remainder).padStart(2,'0')}`;
                }
                const exportReady=active&&state==='saved'&&!!snapshot.masterRecordLocal
                    &&!!snapshot.masterRecordLocalFinalized&&!choosing&&!saving;
                const exportTitle=saving
                    ?'Saving the completed RECORD MASTER take; the local take stays kept'
                    :exportReady
                    ?'Save the completed local RECORD MASTER take plus its aligned input/loop/drone/sampler DRY/WET stems to a chosen destination'
                    :'Record and finish a local RECORD MASTER take before exporting';
                for(const exportButton of [exportMasterBtn,exportInputBtn,exportAllBtn]){
                    if(!exportButton)continue;
                    exportButton.disabled=!exportReady;
                    exportButton.title=exportTitle;
                }
            }
            const metroOn=!!snapshot.metronomeEnabled,metroFlash=metroOn&&!!snapshot.metronomeFlash;
            metroButton.textContent=metroOn?`${metroLabel} [ON]`:metroLabel;metroButton.setAttribute('aria-pressed',String(metroOn));
            metroButton.style.color=metroOn?(metroFlash?'#000':'#0f0'):'inherit';metroButton.style.borderColor=metroOn?'#0f0':'currentColor';metroButton.style.backgroundColor=metroFlash?'#0f0':'transparent';
            if(document.activeElement!==metroVolume)metroVolume.value=snapshot.metronomeVolume??0.5;
            document.getElementById('metroVolDisplay').textContent=Number(snapshot.metronomeVolume??0.5).toFixed(2);
            stopAll.disabled=!active;clearAll.disabled=!active||busy;
            const historyAvailable=id=>Number.isInteger(id)&&id>=0&&['playing','stopped','stopping','queued'].includes(snapshot.tracks[id]?.state);
            globalUndo.disabled=!active||!historyAvailable(snapshot.nextUndo);
            globalRedo.disabled=!active||!historyAvailable(snapshot.nextRedo);
            globalUndo.textContent=snapshot.nextUndo>=0?`UNDO L${snapshot.nextUndo+1}`:'UNDO';
            globalRedo.textContent=snapshot.nextRedo>=0?`REDO L${snapshot.nextRedo+1}`:'REDO';
            if(document.activeElement!==autoPlay)autoPlay.checked=snapshot.autoPlayAfterRecord;
            document.getElementById('activeCount').textContent=`${snapshot.tracks.filter(t=>t.state!=='empty').length}/20`;
            window.AionGlobalStatus(snapshot,mode,{body:document.body,header:masterHeader,recording:document.getElementById('recStatus'),label:masterLabel});
            rows.forEach((r,i)=>{
                const t=snapshot.tracks[i];
                const sources=snapshot.tracks.map((s,id)=>id!==i&&s.length?id:-1).filter(id=>id>=0);
                const mergeKey=sources.join(',');
                if(r.mergeKey!==mergeKey){const selected=r.mergeSource.value;r.mergeSource.replaceChildren(new Option('-',''),...sources.map(id=>new Option(String(id+1),String(id))));r.mergeSource.value=sources.includes(Number(selected))&&selected!==''?selected:'';r.mergeKey=mergeKey;}
                if(!t.waveformId){r.waveformId=0;r.wavePeaks=null;}
                else if(t.wavePeaks){r.waveformId=t.waveformId;r.wavePeaks=t.wavePeaks;}
                if(document.activeElement!==r.name)r.name.value=t.name??'';
                r.row.className=`loop ${t.state}`;
                // A transient audio liveness refresh must not disable the captured
                // main button and implicitly release an active 600 ms/4 s press.
                const mainCaptured=r.main._capturedPointer!==undefined
                    &&(!r.main.hasPointerCapture||r.main.hasPointerCapture(r.main._capturedPointer));
                r.row.querySelectorAll('[data-native-control]').forEach(e=>{if(e!==r.main||!mainCaptured)e.disabled=!active;});r.name.disabled=false;
                r.main.disabled=(!active&&!mainCaptured)||t.state==='finalizing'||(t.state==='empty'&&snapshot.freeFrames===0);
                r.main.textContent=t.state==='finalizing'?'SAVING':['armed','queued'].includes(t.state)?'CANCEL':t.state==='stopping'?'STOP NOW':actionFor(t)==='substitute'?'REPLACE':actionFor(t).toUpperCase();r.main.setAttribute('aria-label',`Loop ${i+1}: ${r.main.textContent}`);r.main.title=r.main.getAttribute('aria-label');
                const status=window.AionLoopStatus(t,snapshot.sampleRate);
                r.row.querySelector(`#loop-state-symbol-${i}`).textContent=status.symbol;
                r.row.querySelector(`#loop-state-text-${i}`).textContent=status.text;
                r.row.querySelector(`#loop-extra-info-${i}`).textContent=status.extra;
                r.volumeMidi.update(t.volume,!!snapshot.midi?.bindings[33+i]);
                if(document.activeElement!==r.feedback)r.feedback.value=t.feedback;
                r.row.querySelector(`#loop-vol-display-${i}`).textContent=`${t.volume<=0?'-inf':(20*Math.log10(t.volume)).toFixed(1)}dB`;
                r.row.querySelector(`#loop-fbk-display-${i}`).textContent=`${Math.round(t.feedback*100)}%`;
                r.panMidi.update(t.pan,!!snapshot.midi?.bindings[53+i]);
                if(document.activeElement!==r.speed)r.speed.value=t.playbackRate;
                if(document.activeElement!==r.start)r.start.value=t.startDelay??0;
                r.row.querySelector(`#loop-delay-display-${i}`).textContent=`${Math.floor((t.startDelay??0)*(t.length/snapshot.sampleRate*1000))}ms`;
                r.row.querySelector(`#loop-pan-display-${i}`).textContent=t.pan;
                r.row.querySelector(`#loop-speed-display-${i}`).textContent=`${t.playbackRate.toFixed(2)}x`;
                const editing=['armed','recording','overdubbing','substituting','multiplying','finalizing'].includes(t.state);
                r.speed.disabled=!active||editing;r.half.disabled=!active||editing||!t.length;
                r.reset.disabled=!active||editing||t.playbackRate===1;
                r.retrigger.disabled=!active||!t.length||editing;
                r.stut.disabled=!active||t.state!=='playing';r.stut.classList.toggle('btn-active',!!t.stuttering);
                r.undo.disabled=!active||!t.undoCount||!(['playing','stopped','stopping','queued'].includes(t.state));
                r.redo.disabled=!active||!t.redoCount||!(['playing','stopped','stopping','queued'].includes(t.state));
                r.reverse.checked=!!t.reverse;
                r.mult.disabled=!active||!t.length||!['playing','stopped','stopping','multiplying','queued'].includes(t.state)||snapshot.tracks.some((other,id)=>id!==i&&['armed','recording','overdubbing','substituting','multiplying','finalizing'].includes(other.state));
                r.normalize.disabled=!active||!t.length||!['playing','stopped','queued','stopping'].includes(t.state)||snapshot.tracks.some(t=>['armed','recording','overdubbing','substituting','multiplying','finalizing'].includes(t.state));
                r.load.disabled=!active||t.state!=='empty'||!!t.length||!!snapshot.loadBusy;
                const mergeBusy=snapshot.tracks.some(t=>['armed','recording','overdubbing','substituting','multiplying','finalizing'].includes(t.state));
                r.mergeSource.disabled=!active||mergeBusy;
                r.mergeGo.disabled=!active||mergeBusy||!['empty','playing','stopped','queued','stopping'].includes(t.state)||!sources.includes(Number(r.mergeSource.value))||r.mergeSource.value==='';
                r.solo.setAttribute('aria-pressed',String(t.solo));r.solo.style.cssText=t.solo?'background:#ff0;color:#000;border-color:#ff0':'';
                r.mute.style.background=t.muted?'#f00':'';
                r.mute.style.color=t.muted?'#000':'';
                r.mute.style.borderColor=t.muted?'#f00':'';
                r.mute.textContent=t.muted?'UNM':'MUTE';r.mute.setAttribute('aria-pressed',String(t.muted));
                const input=snapshot.liveInput,live=input?.track===i&&input.startFrame===t.captureStartFrame?{...input,syncMode:['off','static','dynamic'][snapshot.syncMode],now:snapshot.frame/snapshot.sampleRate,barDuration:snapshot.barLength}:null;
                const recording=t.state==='recording'&&t.dynamicRecorded;
                const progress=recording?Math.min(1,Math.max(0,(snapshot.frame-t.captureStartFrame)/snapshot.sampleRate/(snapshot.syncMode===0?10:snapshot.gridLength))):(t.stutterClock?t.clockProgress:(t.length?t.position/t.length:0));
                const waveLoop={state:t.state,waveformId:t.waveformId,graph:recording?{startTime:t.captureStartFrame/snapshot.sampleRate}:null,wavePeaks:r.waveformId===t.waveformId?r.wavePeaks:null};
                const drawPlan=window.AionWaveformRepaintPlan(r.canvas,waveLoop,progress,live,snapshot.generation,r.waveformRepaint);
                if(drawPlan!==r.waveformRepaint||drawPlan===null){r.waveformRepaint=drawPlan;window.AionDrawWaveform(r.canvas,waveLoop,progress,live);}
                window.AionRenderAsciiLoopMeter(r.vu,window.AionLoopMeter(t));
            });
            liveRows.forEach((r,i)=>{
                const t=snapshot.tracks[i],view=window.AionLiveLoopStatus(t,i);
                r.row.className=view.className;r.text.textContent=view.text;
                r.text.style.color=r.number.style.color=r.name.style.color=view.color;
                r.name.textContent=view.name;r.reverse.checked=!!t.reverse;r.reverse.disabled=!active;
            });
            if(liveMasterRow){
                const master=Number(snapshot.masterGain??0);
                if(document.activeElement!==liveMasterRow.volume&&Number(liveMasterRow.volume.value)!==master)liveMasterRow.volume.value=master;
                liveMasterRow.volume.disabled=!active;
                if(liveMasterRow.label)liveMasterRow.label.textContent=master.toFixed(2);
                const rm=snapshot.recordMeter||{};
                window.AionRenderLoopMeter(liveMasterRow.meter,window.AionLoopMeter({
                    meterRmsLeft:rm.rmsLeft,meterRmsRight:rm.rmsRight,
                    meterPeakLeft:rm.peakLeft,meterPeakRight:rm.peakRight,meterClipped:rm.clipped
                }));
                // Renderer initialization defaults to the loop-output description;
                // keep the pre-limiter performed-mix reading after refresh.
                if(liveMasterRow.meter){
                    liveMasterRow.meter.removeAttribute('aria-disabled');
                    liveMasterRow.meter.title='RMS / held sample peak · dBFS (pre-limiter performed M-tap mix after faders/pan/mute and master gain; excludes monitor/click)';
                    liveMasterRow.meter.setAttribute('aria-label','Master pre-limiter performed mix level');
                }
            }
            if(liveInputRow){
                const strip=snapshot.mixer?.inputs?.[0];
                if(strip){
                    if(document.activeElement!==liveInputRow.volume){
                        liveInputRow.volume.value=strip.fader;
                        if(liveInputRow.label)liveInputRow.label.textContent=Number(strip.fader).toFixed(2);
                    }
                    liveInputRow.volume.disabled=!active;
                    if(liveInputRow.mute){
                        liveInputRow.mute.disabled=!active;
                        liveInputRow.mute.style.background=strip.mute?'#f00':'#222';liveInputRow.mute.style.color=strip.mute?'#000':'#fff';
                        liveInputRow.mute.setAttribute('aria-pressed',String(!!strip.mute));
                    }
                }
                const im=snapshot.inputMeter||{};
                window.AionRenderLoopMeter(liveInputRow.meter,window.AionLoopMeter({
                    meterRmsLeft:im.rmsLeft,meterRmsRight:im.rmsRight,
                    meterPeakLeft:im.peakLeft,meterPeakRight:im.peakRight,meterClipped:im.clipped
                }));
                // First renderer initialization defaults to the loop-output
                // description; keep the input strip's capture semantics after refresh.
                if(liveInputRow.meter){
                    liveInputRow.meter.title='RMS / held sample peak · dBFS (input post-FX/fader/pan, before mute/solo)';
                    liveInputRow.meter.setAttribute('aria-label','Input 0 capture level');
                }
            }
            liveMixerRows.forEach((r,i)=>{
                const t=snapshot.tracks[i],color=t.length?'#0f0':'#444';
                r.edit.update(t.volume,!!snapshot.midi?.bindings[33+i]);
                r.value.textContent=t.volume.toFixed(2);r.label.style.color=color;r.strip.style.borderTopColor=color;
                r.volume.disabled=r.mute.disabled=r.solo.disabled=!active;
                r.mute.style.background=t.muted?'#f00':'#222';r.mute.style.color=t.muted?'#000':'#fff';r.mute.setAttribute('aria-pressed',String(t.muted));
                r.solo.style.background=t.solo?'#ff0':'#222';r.solo.style.color=t.solo?'#000':'#fff';r.solo.setAttribute('aria-pressed',String(t.solo));
                window.AionRenderLoopMeter(r.meter,window.AionLoopMeter(t));
            });
            syncLiveMixerInventory(snapshot);
            syncLiveDroneCards(snapshot);
            syncLiveSamplerCards(snapshot);
            refreshLiveDrones(snapshot);
            refreshLiveSamplers(snapshot);
            refreshLiveDroneStrips(snapshot,active);
            refreshLiveSamplerStrips(snapshot,active);
            window.AionLivePanelState(snapshot);
            document.getElementById('odModeIndicator').style.display=mode==='overdub'?'':'none';
            document.getElementById('subModeIndicator').style.display=mode==='substitute'?'':'none';
            syncModes.forEach((radio,index)=>radio.checked=snapshot.syncMode===index);
            for(const [id,element] of Object.entries(timingControls))if(document.activeElement!==element){if(element.type==='checkbox')element.checked=!!snapshot[id];else element.value=snapshot[id];}
            document.getElementById('dynamicOptionsPanel').style.display=snapshot.syncMode===2?'':'none';
            const nextMarkers=`${snapshot.syncMode}:${snapshot.syncBars}:${snapshot.syncNum}`;
            if(markerKey!==nextMarkers){window.AionSyncMarkup(snapshot);markerKey=nextMarkers;}
            document.getElementById('loopLength').textContent=`${snapshot.gridLength.toFixed(2)}s`;
            document.getElementById('playhead').style.left=snapshot.syncMode===0?'0%':`${snapshot.gridPosition*100}%`;
            const armed=snapshot.tracks.find(t=>t.state==='armed');
            const pulse=active&&snapshot.countInFlash;
            const masterModule=document.getElementById('mod-master');
            masterModule.style.borderColor=pulse?(pulse===2?'#f00':'#ff0'):'';
            masterModule.style.boxShadow=pulse?`0 0 10px ${pulse===2?'#f00':'#ff0'}`:'';
            const db=value=>value>0?`${(20*Math.log10(value)).toFixed(1)} dBFS`:'-inf dBFS';
            document.getElementById('master-ascii-vu').textContent=`MASTER | ${db(snapshot.masterPeak??snapshot.outputPeak)}`;
            status.textContent=error || (!active?'Waiting for audio. Enable the audio device or host processing.':
                snapshot.tracks.some(t=>t.stopPending)?'Recording: finish scheduled at the next bar. Press FINISH again to stop now.':
                armed?`Armed: recording starts in ${Math.max(0,(armed.scheduledFrame-snapshot.syncFrame)/snapshot.sampleRate).toFixed(2)}s. Press CANCEL to disarm.`:
                snapshot.tracks.some(t=>t.finalizationFailed)?'Take finalization failed; existing audio was kept.':
                snapshot.poolFull?'Recording stopped: session audio memory is full. Clear a loop to free space.':
                snapshot.audioReset?'Session audio cleared after a sample-rate change.':
                `INPUT ${db(snapshot.inputPeak)} | OUTPUT ${db(snapshot.outputPeak)} | ${(snapshot.freeFrames/snapshot.sampleRate).toFixed(1)}s recording capacity remaining${busy?' | applying...':''}`);
            projectNameEditor.sync();
            if(saveProjectButton)saveProjectButton.textContent=snapshot.projectSaveBusy?'CANCEL SAVE':'SAVE PROJ';
            const awaitingReplace=snapshot.projectOpenState==='awaitingReplace';
            projectOpenConfirm.style.display=awaitingReplace?'':'none';
            if(awaitingReplace){
                projectOpenConfirmText.textContent=`REPLACE "${snapshot.projectOpenFilename||'PROJECT'}"? THE CURRENT STOPPED SESSION WILL BE DISCARDED.`;
                projectOpenReplaceButton.disabled=projectOpenCancelButton.disabled=projectOpenConfirmPending;
            }
            if(loadProjectButton)loadProjectButton.textContent=snapshot.projectOpenBusy
                ?(awaitingReplace?'CONFIRM REPLACE':'CANCEL OPEN'):'LOAD PROJ';
            if(reopenProjectButton){
                reopenProjectButton.disabled=!snapshot.projectReopenAvailable
                    ||snapshot.projectOpenBusy||snapshot.projectSaveBusy;
                reopenProjectButton.title=snapshot.projectReopenAvailable
                    ?`Reopen ${snapshot.projectReopenFilename||'the last project'} without browsing`
                    :'No recently saved or opened project is available';
            }
            if(recoverProjectButton){
                const recover=!!snapshot.projectRecoveryAvailable;
                recoverProjectButton.style.display=recover?'':'none';
                recoverProjectButton.disabled=!recover||snapshot.projectOpenBusy
                    ||snapshot.projectSaveBusy||snapshot.projectAutosaveBusy;
                recoverProjectButton.title=recover
                    ?`Recover ${snapshot.projectRecoveryDisplayName||snapshot.projectRecoveryFilename||'the autosave'}${snapshot.projectRecoveryCreatedUtc?` from ${snapshot.projectRecoveryCreatedUtc}`:''}`
                    :'No validated autosave recovery is available';
            }
            if(exportRppButton){
                const rppBusy=!!snapshot.reaperExportBusy;
                const rppChoosing=rppBusy&&snapshot.reaperExportState==='choosing';
                exportRppButton.textContent=rppBusy?(rppChoosing?'CHOOSING...':'SAVING RPP'):'EXPORT RPP';
                exportRppButton.disabled=!active||rppBusy;
                exportRppButton.title=rppChoosing
                    ?'Choose a REAPER project destination in the native dialog'
                    :'Export every committed stopped loop to a REAPER .rpp project plus relative WAV media';
            }
            if(forgetRecentButton){
                const recent=!!snapshot.projectReopenAvailable;
                forgetRecentButton.style.display=recent?'':'none';
                forgetRecentButton.disabled=!recent
                    ||snapshot.projectOpenBusy||snapshot.projectSaveBusy;
                forgetRecentButton.title=recent
                    ?`Forget ${snapshot.projectReopenFilename||'the recent project'} without deleting the archive`
                    :'No recently saved or opened project is available';
            }
            if(snapshot.projectSaveStatus)status.textContent+=` | ${snapshot.projectSaveStatus}`;
            if(snapshot.projectOpenStatus)status.textContent+=` | ${snapshot.projectOpenStatus}`;
            if(snapshot.exportStatus)status.textContent+=` | ${snapshot.exportStatus}`;
            if(snapshot.masterRecordStatus)status.textContent+=` | ${snapshot.masterRecordStatus}`;
            if(snapshot.reaperExportStatus)status.textContent+=` | ${snapshot.reaperExportStatus}`;
            if(snapshot.loadStatus)status.textContent+=` | ${snapshot.loadStatus}`;
        }
        // DRONE_UI_MODEL_BEGIN
        // Pure presentation helpers for the native drone rack. Kept free of DOM
        // and bridge access so the unchanged reference note math stays testable.
        function createDroneUiModel() {
            const waveNames = ['sine', 'triangle', 'sawtooth', 'square', 'pulse'];
            const waveLabels = ['SIN', 'TRI', 'SAW', 'SQR', 'PLS'];
            const noiseNames = ['white', 'pink', 'brown'];
            const noiseLabels = ['WHT', 'PNK', 'BRN'];
            const filterNames = ['lowpass', 'highpass', 'bandpass', 'notch'];
            const filterLabels = ['LP', 'HP', 'BP', 'NT'];
            const rhythmNames = ['Harmonic', 'Dissonant', 'Random', 'Euclidean 4', 'Techno', 'Chaos', 'Fill'];
            const scaleNames = ['Octaves','Major','Minor','PentMaj','PentMin','WholeTone','Diminish','Octatonic','Aeolian','Ionian','Maj7','Min7','4ths/5ths','SuperOct','FifthsUp','Chrom','Micro1','Micro2','Wide','Tritones','Just Maj 432Hz','Sacred Penta 528Hz','Halo Lydian 444Hz','Sacred Drone 111Hz','Overtone Rite 111Hz','Devil Locrian 666Hz','Diabolus Tritone 432Hz','Black Augmented 666Hz','Unholy Dim 666Hz','Wolf Fifth 436Hz','Beat Drive 444Hz','Cluster Storm 440Hz','Detuned Chrom 466Hz','Rast Quarter 440Hz','Hijaz Quarter 432Hz','Quarter Chrom 440Hz','Bohlen-Pierce 121Hz','19-TET Ghost 432Hz'];
            const clamp = (value, minimum, maximum) => Math.max(minimum, Math.min(maximum, Number.isFinite(value) ? value : minimum));
            // Exactly the preserved reference display rule: fractional MIDI
            // offsets remain microtonal and show the nearest-semitone cents.
            const noteName = offset => {
                const noteMap = ['C','C#','D','D#','E','F','F#','G','G#','A','A#','B'];
                const midi = 36 + offset, nearest = Math.round(midi), cents = Math.round((midi - nearest) * 100);
                const noteIndex = ((nearest % 12) + 12) % 12, octave = Math.floor(nearest / 12) - 1;
                let name = noteMap[noteIndex] + octave;
                if (cents !== 0) name += (cents > 0 ? '+' : '') + cents + 'c';
                return name;
            };
            const stepPitch = value => (clamp(value, 0, 1) - 0.5) * 24;
            // Drag axis locks to the dominant direction after a small dead zone.
            const dragValue = (drag, dx, dy) => {
                if (!drag.axis) {
                    if (Math.abs(dx) < 6 && Math.abs(dy) < 6) return null;
                    drag.axis = Math.abs(dy) >= Math.abs(dx) ? 'pitch' : 'velocity';
                }
                if (drag.axis === 'pitch') return { field: 'pitch', value: clamp(drag.startPitch - dy / drag.height, 0, 1) };
                return { field: 'velocity', value: clamp(drag.startVelocity + dx / drag.width, 0, 1) };
            };
            // Chain letters are the native routing codes: Dusk is K, not D.
            const fxTarget = letter => {
                const named = { Q: 'equalizer', C: 'compressor', D: 'delay', K: 'dusk', Z: 'zigZ', G: 'griz' }[letter];
                if (named) return { effect: named };
                const index = { T: 0, O: 1, F: 2 }[letter];
                return index === undefined ? null : { effect: 'drive', index };
            };
            const fxEnabled = (letter, chain) => {
                const target = fxTarget(letter);
                if (!target) return false;
                const entry = target.index === undefined ? chain?.[target.effect] : chain?.drives?.[target.index];
                return !!entry?.enabled;
            };
            // One exact chain-toggle request per supported drone effect letter. The
            // displayed order travels with the toggle so the effect is actually
            // routed, and enabling appends a missing letter within the 16-slot bound.
            const fxToggle = (letter, chain, order) => {
                const target = fxTarget(letter);
                if (!target) return null;
                const enabled = !fxEnabled(letter, chain);
                const request = { action: 'chainSet', effect: target.effect, enabled };
                if (target.index !== undefined) request.index = target.index;
                let routing = String(order || '');
                if (enabled) {
                    if (!routing.includes(letter) && routing.length < 16) routing += letter;
                }
                if (routing) request.order = routing;
                return request;
            };
            // The reference updateDroneUI palette/labels, driven by the native
            // audio-owned transport stage published in the snapshot.
            const stateInfo = value => {
                const state = ['stopped', 'armed', 'playing', 'stopping'].includes(value) ? value : 'stopped';
                const color = state === 'playing' ? '#0f0' : state === 'armed' ? '#ff0' : state === 'stopping' ? '#ffaa00' : '#0ff';
                return { state, label: state.toUpperCase(), color };
            };
            // The reference GET selector copies the chosen drone into this one.
            const copyRequest = (source, destination) => ({ action: 'copy', id: source, target: destination });
            return { waveNames, waveLabels, noiseNames, noiseLabels, filterNames, filterLabels, rhythmNames, scaleNames, clamp, noteName, stepPitch, dragValue, fxTarget, fxEnabled, fxToggle, copyRequest, stateInfo };
        }
        // DRONE_UI_MODEL_END
        function createDroneUi() {
            const container = document.getElementById('drone-instances-container');
            const model = createDroneUiModel();
            const entries = [];
            let builtCount = -1;
            const escapeAttr = value => String(value ?? '').replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
            const format = value => Number.isFinite(Number(value)) ? String(Math.round(Number(value) * 1000) / 1000) : '0';
            const current = id => snapshot?.drones?.[id];
            const send = request => rpc({ operation: 'drone', ...request })
                .then(reply => { if (!reply.ok) throw Error(reply.error || 'Drone command failed'); return reply; })
                .catch(e => notify(e.message));
            const togglePlay = id => send({ action: 'toggle', id });
            const setVolume = (id, value) => send({ action: 'param', id, key: 'volume', value });
            const toggleMute = id => {
                const d = current(id);
                return d ? send({ action: 'mute', id, value: !d.muted })
                    : Promise.resolve({ ok: false, error: 'Unknown drone' });
            };
            const toggleSolo = id => {
                const d = current(id);
                if(!d)return Promise.resolve({ ok: false, error: 'Unknown drone' });
                if(!enabled()||!Number.isSafeInteger(snapshot?.generation)||snapshot.generation<=0){
                    const failure='Audio is not ready to solo drone';
                    notify(failure);
                    return Promise.resolve({ ok: false, error: failure });
                }
                return send({ action: 'solo', id, generation: snapshot.generation, expiresAt: Date.now() + 3000 });
            };
            // Drone targets provision the SAME regular panels as loop/input FX.
            const droneFxCatalog = window.AionEffectCatalog.filter(meta => 'QCDTFBKZG'.includes(meta.letter))
                .concat([{key:'overdrive',letter:'O',name:'Overdrive',toggle:'Odrv',color:'red',panelKey:'drive'}]);
            const droneFxByLetter = new Map(droneFxCatalog.map(meta => [meta.letter,meta]));
            const droneReverbPresetNames = ['small','studio','medium','large','hall','plate','bright-plate','spring','cathedral','washed-out','tight-drum','ambient-cloud','dark-cave','dub-space','vocal-room','garage','shimmer-hall'];
            // Native drone WAV export: one wet destination plus its dry sibling.
            const droneExportFilename=(drone,now)=>{
                const number=Number(drone?.id??0)+1;
                const label=String(drone?.name||'').trim();
                const safe=label?`${label.replace(/[^a-z0-9]/gi,'_')}_`:'';
                return `${safe}Drone_${number}_${now}.wav`;
            };
            const droneExportRequest=(id,drone,generation,now)=>({
                operation:'drone',action:'export',id,generation,
                filename:droneExportFilename(drone,now),expiresAt:now+4000});
            const requestDroneExport=id=>{
                const drone=current(id);
                if(!drone)return Promise.resolve({ok:false,error:'Unknown drone'});
                if(!snapshot?.audioReady||!Number.isSafeInteger(snapshot.generation)||snapshot.generation<=0){
                    const failure='Audio is not ready to export drone WAV';
                    notify(failure);return Promise.resolve({ok:false,error:failure});
                }
                if(snapshot.exportBusy){
                    const failure=snapshot.exportStatus||'A WAV export is already in progress';
                    notify(failure);return Promise.resolve({ok:false,error:failure});
                }
                return rpc(droneExportRequest(id,drone,snapshot.generation,Date.now()))
                    .then(reply=>{
                        if(!reply?.ok)throw Error(reply?.error||'Drone WAV export unavailable');
                        return reply;
                    })
                    .catch(e=>{const failure=String(e?.message??e);notify(failure);return {ok:false,error:failure};});
            };
            const fxScopes = new Map(), fxReplies = new Map(), fxQueues = new Map(), fxReturnRoots = new Map();
            let droneSynthPresetTail=Promise.resolve();
            const paramRevisions = new Map();
            let userPresetRevisionState = {generation: null, revision: null};
            const enqueueSynthPresetWork=work=>{
                const pending=droneSynthPresetTail.then(work).catch(error=>{
                    const failure=String(error?.message??error);
                    notify(failure);
                    return {ok:false,error:failure};
                });
                droneSynthPresetTail=pending;
                return pending;
            };
            const sameDroneChain = (left,right) => JSON.stringify(left??null) === JSON.stringify(right??null);
            const droneFxChain = id => {
                const snap=current(id)?.chain??null,reply=fxReplies.get(id);
                if(!reply)return snap;
                if(reply.generation!==snapshot?.generation){fxReplies.delete(id);return snap;}
                // Once the polled snapshot reflects the accepted reply, stop
                // caching it. A reply still newer than its base snapshot is used
                // until then; any other snapshot is an external owner change.
                if(sameDroneChain(snap,reply.chain)){fxReplies.delete(id);return snap;}
                if(sameDroneChain(snap,reply.base))return {...reply.chain,revision:reply.revision};
                fxReplies.delete(id);return snap;
            };
            const cacheDroneFxReply=(id,generation,reply)=>{
                if(reply?.chain&&Number.isSafeInteger(reply.chainRevision)){
                    const prior=fxReplies.get(id),snap=current(id)?.chain??null;
                    const base=prior&&prior.generation===generation&&sameDroneChain(snap,prior.base)?prior.base:snap;
                    fxReplies.set(id,{generation,chain:reply.chain,revision:reply.chainRevision,base});
                }
            };
            const droneFxEntry = (chain,meta) => 'TOF'.includes(meta.letter)
                ? chain?.drives?.[{T:0,O:1,F:2}[meta.letter]] : chain?.[meta.key === 'eq' ? 'equalizer' : meta.key];
            const droneFxSchema = meta => {
                if(!meta)return null;
                if(meta.letter==='B')return {names:['volume','mix','duration','decay','damp','predelay'],presets:droneReverbPresetNames};
                return window.AionEffectUiSchemas?.[{T:'distortion',O:'overdrive',F:'fuzz'}[meta.letter] || meta.key];
            };
            const droneFxIndex=(schema,position,length)=>{
                if(!schema||!Array.isArray(schema.names)||position<0||position>=schema.names.length)return -1;
                const index=Array.isArray(schema.indices)?schema.indices[position]:position;
                return Number.isInteger(index)&&index>=0&&index<length?index:-1;
            };
            const droneFxRequest = (id,meta,action,data={}) => {
                const generation=snapshot?.generation;
                const pending=(fxQueues.get(id)||Promise.resolve()).then(async()=>{
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const expected=droneFxChain(id)?.revision;
                    const read=await rpc({operation:'drone',action:'chainGet',id});
                    if(read?.chain)read.chain={...read.chain,revision:read.chainRevision};
                    if(!read?.ok||!Number.isSafeInteger(read.chain?.revision)
                        ||(expected!==undefined&&read.chain.revision!==expected)){
                        if(expected!==undefined)fxReplies.delete(id);
                        throw Error(read?.error||'Drone FX changed; retry the edit');
                    }
                    const settings=droneFxEntry(read.chain,meta),schema=droneFxSchema(meta);
                    if(!settings)throw Error('Drone effect controls are not ready');
                    const request={operation:'drone',action:'chainSet',id,expectedRevision:read.chain.revision,
                        effect:meta.key==='eq'?'equalizer':meta.key};
                    if('TOF'.includes(meta.letter)){request.effect='drive';request.index={T:0,O:1,F:2}[meta.letter];}
                    if(action==='toggle')request.enabled=!settings.enabled;
                    else if(action==='enable')request.enabled=!!data.enabled;
                    else if(action==='reset')request.reset=true;
                    else if(action==='preset'){
                        if(!schema||!Array.isArray(schema.presets))throw Error('Drone effect controls are not ready');
                        if(meta.letter==='B'){
                            const name=String(data.preset??'');
                            if(!schema.presets.includes(name))throw Error('Unknown drone reverb preset');
                            request.preset=name;
                        }else{
                            const index=schema.presets.indexOf(data.preset);
                            if(index<0)throw Error('Unknown drone effect preset');
                            request.preset=index+1;
                        }
                    }else if(action==='engine'){
                        if(String(data.engine)!=='convolution')throw Error('Drone reverb supports convolution engine only');
                        request.engine='convolution';
                    }else if(action==='repeats'){
                        request.repeatMode=data.repeatMode;request.repeatCount=data.repeatCount;
                    }else{
                        if(!schema||!Array.isArray(schema.names))throw Error('Drone effect controls are not ready');
                        let patch=data.values || (data.parameter!==undefined?{[data.parameter]:Number(data.value)}:{});
                        if(action==='width'){
                            const curve=await rpc({operation:'equalizer',action:'curve',droneId:id,band:data.band,edge:data.edge});
                            if(!curve?.ok||!Number.isFinite(curve.bandwidthQ))throw Error(curve?.error||'EQ bandwidth unavailable');
                            patch={[`p${data.band}Q`]:curve.bandwidthQ};
                        }else if(action!=='set')throw Error('Unknown drone effect action');
                        if(!Array.isArray(settings.values))throw Error('Invalid drone effect values');
                        const values=[...settings.values];
                        for(const [key,value]of Object.entries(patch)){
                            const index=droneFxIndex(schema,schema.names.indexOf(key),values.length);
                            if(index<0||!Number.isFinite(Number(value)))throw Error('Invalid drone effect parameter');
                            values[index]=Number(value);
                        }
                        request.values=values;
                    }
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const reply=await rpc(request);
                    if(!reply?.ok)throw Error(reply?.error||'Drone effect edit failed');
                    cacheDroneFxReply(id,generation,reply);
                    return reply;
                }).catch(error=>{notify(error.message);return {ok:false,error:error.message};});
                fxQueues.set(id,pending);
                return pending;
            };
            // Shared order-only factory/user chain presets for the drone card.
            // Factory orders the drone cannot render are listed but honestly
            // marked unavailable; saved user presets route by stable ID and keep
            // native-exact chain positions, including unsupported metadata letters.
            const droneChainCodes='BVDTFOCKQAZGH';
            const droneCanonicalPresetOrder=order=>{
                const text=String(order??'').toUpperCase();
                if(!text||text.length>16)return false;
                for(const letter of text)if(!droneChainCodes.includes(letter))return false;
                return new Set(text).size===text.length;
            };
            const droneChainPresetCatalog=snapshot=>{
                const entries=[],seen=new Set();
                const source=Array.isArray(snapshot?.chainPresets)?snapshot.chainPresets:[];
                for(const preset of source){
                    if(!preset||preset.kind==='user'||preset.id!=null)continue;
                    const name=String(preset.name??''),order=String(preset.order??'').toUpperCase();
                    if(!name)continue;
                    const canonical=droneCanonicalPresetOrder(order);
                    const unsupported=[...new Set([...order].filter(letter=>!droneFxByLetter.has(letter)&&droneChainCodes.includes(letter)))];
                    const reason=!canonical?'unsupported chain order':(unsupported.length?`unsupported effects ${unsupported.join('/')}`:'');
                    entries.push({kind:'factory',value:'factory:'+name,name,order,label:'[CHAIN] '+name,disabled:!!reason,
                        title:reason?`Unavailable on drones: ${reason}`:`Chain order only: ${order}; keep current effect settings`});
                }
                const userSources=[];
                if(Array.isArray(snapshot?.mixer?.chainPresets))userSources.push(...snapshot.mixer.chainPresets);
                for(const preset of source)if(preset&&(preset.kind==='user'||(preset.kind!=='factory'&&preset.id!=null)))userSources.push(preset);
                for(const preset of userSources){
                    if(!preset)continue;
                    const id=Number(preset.id),name=String(preset.name??''),order=String(preset.order??'').toUpperCase();
                    if(!name||!Number.isInteger(id)||id<1||id>0xfffffffe||seen.has(id))continue;
                    seen.add(id);
                    const canonical=droneCanonicalPresetOrder(order);
                    const reason=canonical?'':'chain needs repeated or unsupported letters';
                    entries.push({kind:'user',value:'user:'+String(id),id,name,order,label:'[CHAIN] '+name,disabled:!canonical,
                        title:reason?`Unavailable on drones: ${reason}`:`User chain preset: order only, keep effect settings (${order})`});
                }
                return entries;
            };
            const syncDroneChainPresetOptions=(select,entries)=>{
                const key=JSON.stringify(entries.map(entry=>[entry.value,entry.label,entry.title,entry.disabled]));
                if(select.dataset.catalogKey===key)return false;
                select.dataset.catalogKey=key;
                const placeholder=document.createElement('option');
                placeholder.value='';placeholder.textContent='-- CHAIN --';
                select.replaceChildren(placeholder);
                for(const entry of entries){
                    const option=document.createElement('option');
                    option.value=entry.value;option.textContent=entry.label;
                    option.title=entry.title;option.disabled=entry.disabled;
                    select.append(option);
                }
                return true;
            };
            const applyDroneChainPreset=(id,value)=>{
                const choice=droneChainPresetCatalog(snapshot).find(entry=>entry.value===value);
                if(!choice){const error='Unknown drone chain preset';notify(error);return Promise.resolve({ok:false,error});}
                if(choice.disabled){notify(choice.title);return Promise.resolve({ok:false,error:choice.title});}
                const generation=snapshot?.generation;
                const pending=(fxQueues.get(id)||Promise.resolve()).then(async()=>{
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const expected=droneFxChain(id)?.revision;
                    const read=await rpc({operation:'drone',action:'chainGet',id});
                    if(!read?.ok||!Number.isSafeInteger(read.chainRevision)
                        ||(expected!==undefined&&read.chainRevision!==expected)){
                        if(expected!==undefined)fxReplies.delete(id);
                        throw Error(read?.error||'Drone FX changed; retry the edit');
                    }
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const request=choice.kind==='factory'
                        ?{operation:'drone',action:'chainPreset',id,preset:choice.name,expectedRevision:read.chainRevision}
                        :{operation:'drone',action:'chainPresetById',id,presetId:choice.id,expectedRevision:read.chainRevision};
                    const reply=await rpc(request);
                    if(!reply?.ok)throw Error(reply?.error||'Drone chain preset rejected');
                    cacheDroneFxReply(id,generation,reply);
                    return reply;
                }).catch(error=>{notify(error.message);return {ok:false,error:error.message};});
                fxQueues.set(id,pending);
                return pending;
            };
            // Factory synth presets are exposed once by the native snapshot.
            // Recall changes only the reference preset's synth parameters; the
            // notes, effect chain/settings and transport stay untouched. The
            // request carries the audio generation, expiry and parameter revision.
            const noteParamRevision=(id,generation,revision)=>{
                if(!Number.isSafeInteger(revision)||revision<0)return false;
                const prior=paramRevisions.get(id);
                if(prior&&prior.generation===generation&&prior.revision>revision)return true;
                paramRevisions.set(id,{generation,revision});
                return true;
            };
            const currentParamRevision=id=>{
                const generation=snapshot?.generation;
                const snapValue=snapshot?.droneParamRevisions?.[id];
                if(typeof snapValue==='number'&&Number.isSafeInteger(snapValue)&&snapValue>=0)
                    noteParamRevision(id,generation,snapValue);
                const known=paramRevisions.get(id);
                return known&&known.generation===generation?known.revision:undefined;
            };
            const currentPresetName=id=>{
                const value=current(id)?.synthPreset;
                return typeof value==='string'?value:'';
            };
            const droneSynthPresetCatalog=source=>{
                const entries=[],seen=new Set();
                const list=Array.isArray(source?.dronePresets)?source.dronePresets:[];
                for(const preset of list){
                    if(!preset||typeof preset.name!=='string'||!preset.name||seen.has(preset.name))continue;
                    if(!preset.params||typeof preset.params!=='object'||Array.isArray(preset.params))continue;
                    seen.add(preset.name);
                    const available=preset.available!==false;
                    const reason=typeof preset.reason==='string'?preset.reason:'';
                    entries.push({value:preset.name,name:preset.name,group:typeof preset.group==='string'?preset.group:'',
                        available,label:preset.name,
                        title:available?(typeof preset.group==='string'&&preset.group?`${preset.group} factory preset`:'Factory drone preset'):
                            `Unavailable: ${reason||'unsupported parameters'}`});
                }
                return entries;
            };
            const syncDroneSynthPresetOptions=(select,entries,selected,catalogPart)=>{
                const saved=typeof selected==='string'?selected:'';
                const known=entries.some(entry=>entry.value===saved);
                const unknown=saved&&!known?saved:'';
                const key=(catalogPart??JSON.stringify(entries.map(entry=>[entry.value,entry.label,entry.title,entry.available])))+(unknown?'|'+unknown:'');
                if(select.dataset.catalogKey!==key){
                    select.dataset.catalogKey=key;
                    const placeholder=document.createElement('option');
                    placeholder.value='';placeholder.textContent='-- PRESET --';
                    select.replaceChildren(placeholder);
                    for(const entry of entries){
                        const option=document.createElement('option');
                        option.value=entry.value;option.textContent=entry.label;
                        option.title=entry.title;option.disabled=!entry.available;
                        select.append(option);
                    }
                    if(unknown){
                        const option=document.createElement('option');
                        option.value=unknown;option.textContent='[SAVED] '+unknown;
                        option.title='Saved preset name is not in this factory catalog; choose a factory preset';
                        option.disabled=true;
                        select.append(option);
                    }
                }
                select.disabled=entries.length===0;
                const title=entries.length
                    ?'Recall a factory drone synth preset (synth parameters only; notes, chain and transport stay)'
                    :'Factory drone synth presets are unavailable in this snapshot';
                if(select.title!==title)select.title=title;
                if(document.activeElement!==select){
                    if(saved&&(known||unknown))select.value=saved;
                    else select.value='';
                }
                return true;
            };
            const applyDroneSynthPreset=(id,value)=>{
                const choice=droneSynthPresetCatalog(snapshot).find(entry=>entry.value===value);
                if(!choice){const error='Unknown factory drone preset';notify(error);return Promise.resolve({ok:false,error});}
                if(!choice.available){notify(choice.title);return Promise.resolve({ok:false,error:choice.title});}
                const generation=snapshot?.generation;
                return enqueueSynthPresetWork(async()=>{
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const expected=currentParamRevision(id);
                    if(!Number.isSafeInteger(expected)||expected<0)
                        throw Error('Drone parameter revision unavailable; refresh state');
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const request={operation:'drone',action:'synthPreset',id,preset:choice.name,
                        expectedRevision:expected,generation,expiresAt:Date.now()+3000};
                    const reply=await rpc(request);
                    if(!reply?.ok)throw Error(reply?.error||'Drone preset rejected');
                    if(!Number.isSafeInteger(Number(reply.paramRevision))||Number(reply.paramRevision)<0)
                        throw Error('Drone preset revision unavailable; refresh state');
                    noteParamRevision(id,generation,Number(reply.paramRevision));
                    return reply;
                });
            };
            const clearDroneSynthPreset=id=>{
                const generation=snapshot?.generation;
                return enqueueSynthPresetWork(async()=>{
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const expected=currentParamRevision(id);
                    if(!Number.isSafeInteger(expected)||expected<0)
                        throw Error('Drone parameter revision unavailable; refresh state');
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const request={operation:'drone',action:'synthPresetClear',id,
                        expectedRevision:expected,generation,expiresAt:Date.now()+3000};
                    const reply=await rpc(request);
                    if(!reply?.ok)throw Error(reply?.error||'Drone preset clear rejected');
                    if(!Number.isSafeInteger(Number(reply.paramRevision))||Number(reply.paramRevision)<0)
                        throw Error('Drone preset revision unavailable; refresh state');
                    noteParamRevision(id,generation,Number(reply.paramRevision));
                    return reply;
                });
            };
            const noteUserPresetRevision=(generation,revision)=>{
                if(!Number.isSafeInteger(revision)||revision<0)return false;
                if(userPresetRevisionState.generation===generation
                    &&typeof userPresetRevisionState.revision==='number'
                    &&userPresetRevisionState.revision>revision)return true;
                userPresetRevisionState={generation,revision};
                return true;
            };
            const currentUserPresetRevision=()=>{
                const generation=snapshot?.generation;
                const snapshotValue=snapshot?.droneUserPresetRevision;
                if(typeof snapshotValue==='number'&&Number.isSafeInteger(snapshotValue)&&snapshotValue>=0)
                    noteUserPresetRevision(generation,snapshotValue);
                return userPresetRevisionState.generation===generation
                    &&Number.isSafeInteger(userPresetRevisionState.revision)
                    ?userPresetRevisionState.revision:undefined;
            };
            const droneUserPresetCatalog=source=>{
                const entries=[],seenIds=new Set(),seenNames=new Set();
                const list=Array.isArray(source?.droneUserPresets)?source.droneUserPresets:[];
                for(const preset of list){
                    if(!preset||!Number.isInteger(preset.id)||preset.id<1||preset.id>0xfffffffe
                        ||seenIds.has(preset.id))continue;
                    const name=typeof preset.name==='string'?preset.name:'';
                    if(!name||seenNames.has(name))continue;
                    seenIds.add(preset.id);seenNames.add(name);
                    entries.push({id:preset.id,value:String(preset.id),name,label:name});
                }
                return entries;
            };
            const saveDroneSynthPreset=(id,name)=>{
                const generation=snapshot?.generation;
                return enqueueSynthPresetWork(async()=>{
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const expected=currentParamRevision(id);
                    const expectedLibrary=currentUserPresetRevision();
                    if(!Number.isSafeInteger(expected)||expected<0)
                        throw Error('Drone parameter revision unavailable; refresh state');
                    if(!Number.isSafeInteger(expectedLibrary)||expectedLibrary<0)
                        throw Error('User preset revision unavailable; refresh state');
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const request={operation:'drone',action:'userPresetSave',id,name,
                        expectedRevision:expected,expectedLibraryRevision:expectedLibrary,
                        generation,expiresAt:Date.now()+3000};
                    const reply=await rpc(request);
                    if(!reply?.ok)throw Error(reply?.error||'Drone user preset save rejected');
                    if(!Number.isSafeInteger(Number(reply.paramRevision))||Number(reply.paramRevision)<0)
                        throw Error('Drone preset revision unavailable; refresh state');
                    if(!Number.isSafeInteger(Number(reply.libraryRevision))||Number(reply.libraryRevision)<0)
                        throw Error('User preset revision unavailable; refresh state');
                    noteParamRevision(id,generation,Number(reply.paramRevision));
                    noteUserPresetRevision(generation,Number(reply.libraryRevision));
                    return reply;
                });
            };
            const applyDroneUserSynthPreset=(id,presetId)=>{
                if(!Number.isSafeInteger(presetId)||presetId<1){
                    const error='Unknown user drone preset';notify(error);
                    return Promise.resolve({ok:false,error});
                }
                const generation=snapshot?.generation;
                return enqueueSynthPresetWork(async()=>{
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const expected=currentParamRevision(id);
                    const expectedLibrary=currentUserPresetRevision();
                    if(!Number.isSafeInteger(expected)||expected<0)
                        throw Error('Drone parameter revision unavailable; refresh state');
                    if(!Number.isSafeInteger(expectedLibrary)||expectedLibrary<0)
                        throw Error('User preset revision unavailable; refresh state');
                    if(!alive||snapshot?.generation!==generation)throw Error('Drone session changed; retry the edit');
                    const request={operation:'drone',action:'userPresetApply',id,presetId,
                        expectedRevision:expected,expectedLibraryRevision:expectedLibrary,
                        generation,expiresAt:Date.now()+3000};
                    const reply=await rpc(request);
                    if(!reply?.ok)throw Error(reply?.error||'Drone user preset apply rejected');
                    if(!Number.isSafeInteger(Number(reply.paramRevision))||Number(reply.paramRevision)<0)
                        throw Error('Drone preset revision unavailable; refresh state');
                    if(!Number.isSafeInteger(Number(reply.libraryRevision))||Number(reply.libraryRevision)<0)
                        throw Error('User preset revision unavailable; refresh state');
                    noteParamRevision(id,generation,Number(reply.paramRevision));
                    noteUserPresetRevision(generation,Number(reply.libraryRevision));
                    return reply;
                });
            };
            const promptSaveDroneSynthPreset=id=>{
                const proposed=String(current(id)?.name||'User Drone');
                const entered=window.prompt('Save Drone Preset\nEnter a name for the current synth parameters:',proposed);
                if(entered===null)return Promise.resolve({ok:false,cancelled:true});
                if(!String(entered).trim()){
                    const error='Enter a drone preset name';notify(error);
                    return Promise.resolve({ok:false,error});
                }
                return saveDroneSynthPreset(id,String(entered));
            };
            const promptLoadDroneSynthPreset=id=>{
                const catalog=droneUserPresetCatalog(snapshot);
                if(!catalog.length){
                    const error='No saved user drone presets';notify(error);
                    return Promise.resolve({ok:false,error});
                }
                const currentName=currentPresetName(id);
                const initial=(catalog.find(entry=>entry.name===currentName)||catalog[0]).name;
                const listText=catalog.map(entry=>`${entry.id}: ${entry.name}`).join('; ');
                const entered=window.prompt(`Load Drone Preset\nSaved: ${listText}\nEnter a saved preset name:`,initial);
                if(entered===null)return Promise.resolve({ok:false,cancelled:true});
                const choice=catalog.find(entry=>entry.name===entered);
                if(!choice){
                    const error='Unknown user drone preset';notify(error);
                    return Promise.resolve({ok:false,error});
                }
                return applyDroneUserSynthPreset(id,choice.id);
            };
            const droneFxTarget=(id,meta,mount)=>({
                kind:'drone',key:meta.key,document,mount,id:name=>`native-drone-${id}-${meta.letter}-${name}`,
                variant:{name:{T:'distortion',O:'overdrive',F:'fuzz'}[meta.letter],code:meta.letter,color:meta.color},
                capabilities:{presets:true,exactRepeats:true,machineEngine:false},
                identity:s=>`${s?.generation}:${id}`,
                label:()=>`${current(id)?.name||`Drone ${id+1}`} — ${meta.name} (${meta.letter})`,
                state:()=>{
                    const entry=droneFxEntry(droneFxChain(id),meta),schema=droneFxSchema(meta);
                    if(!entry||!schema||!Array.isArray(schema.names)||!Array.isArray(entry.values))return null;
                    const values=Object.fromEntries(schema.names.map((name,position)=>{
                        const index=droneFxIndex(schema,position,entry.values.length);
                        return [name,index<0?0:Number(entry.values[index])];
                    }));
                    if(meta.letter==='B'){
                        const presetIndex=Number(entry.preset??0);
                        return {enabled:!!entry.enabled,engine:'convolution',room:entry.room??'studio',
                            preset:presetIndex>0?droneReverbPresetNames[presetIndex-1]||'':'',values,plate:{}};
                    }
                    return {...entry,preset:Array.isArray(schema.presets)?schema.presets[entry.preset-1]||'':'',values};
                },
                ready:s=>!!s?.audioReady,
                dispatch:(action,data)=>droneFxRequest(id,meta,action,data),
                dispatchCommand:request=>droneFxRequest(id,meta,'repeats',request),
                repeatOwner:s=>{
                    if(!s?.audioReady)return null;
                    const chain=current(id)?.chain;
                    return chain?{track:id,epoch:JSON.stringify(chain)}:null;
                },
                toggle:element=>droneFxRequest(id,meta,'enable',{enabled:element.checked}),
                curve:meta.key==='eq'||meta.key==='compressor'?()=>rpc({operation:meta.key==='eq'?'equalizer':'compressor',action:'curve',droneId:id}):undefined,
                midiBound:()=>false,
                syncField:()=>true
            });
            const renderDroneFx=d=>{
                let scope=fxScopes.get(d.id);
                if(!scope){
                    const mount=document.createElement('div');mount.className='effects-grid';mount.style.cssText='grid-column:1 / -1;display:none';
                    mount.dataset.fxScope='drone';mount.dataset.droneId=String(d.id);
                    document.getElementById('fx-controls-container').append(mount);
                    const empty=document.createElement('p');empty.textContent='No effects in chain';mount.append(empty);
                    scope={mount,empty,panels:new Map(),renderedOrder:null};fxScopes.set(d.id,scope);
                }
                equalizer.registerScope(`drone-${d.id}`,d.name||`Drone ${d.id+1}`,scope.mount);
                const order=String(d.signalChain??d.chain?.order??'');
                const letters=[...new Set(order)].filter(letter=>droneFxByLetter.has(letter));
                const emptyText=order&&!letters.length?'No supported effects in this chain; chain positions are preserved':'No effects in chain';
                if(scope.empty.textContent!==emptyText)scope.empty.textContent=emptyText;
                let changed=false;
                for(const [letter,panel]of [...scope.panels])if(!letters.includes(letter)){
                    panel.destroy?.();panel.module?.remove?.();scope.panels.delete(letter);changed=true;
                }
                for(const letter of letters){
                    const meta=droneFxByLetter.get(letter);
                    let panel=scope.panels.get(letter);
                    if(!panel){
                        const target=droneFxTarget(d.id,meta,scope.mount);
                        panel=window.AionCreateEffectPanel({key:meta.panelKey||meta.key,target,rpc,current:()=>snapshot,notify});
                        if(panel.commandStarted||panel.commandSettled){
                            target.dispatchCommand=request=>{
                                panel.commandStarted?.(request);
                                return Promise.resolve(droneFxRequest(d.id,meta,'repeats',request)).finally(()=>panel.commandSettled?.(request));
                            };
                        }
                        scope.panels.set(letter,panel);changed=true;
                    }
                    window.AionFxNavigation?.addReturn(panel.module,()=>fxReturnRoots.get(d.id)||entries.find(entry=>entry.id===d.id)?.root,`Return to ${d.name||`Drone ${d.id+1}`}`);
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
            const openDroneFx=(id,letter,originRoot)=>{
                const d=current(id);if(!d)return;
                const root=originRoot||entries.find(entry=>entry.id===id)?.root;
                if(root)fxReturnRoots.set(id,root);
                const scope=renderDroneFx(d);if(!equalizer.selectScope(`drone-${id}`))return;
                window.AionFxNavigation.reveal(scope.panels.get(letter)?.module||scope.mount);
            };
            const renderDroneLinks=(d,root)=>{
                const links=root.querySelector('[data-drone-fx-links]');
                const order=String(d.signalChain??d.chain?.order??'');
                const name=d.name||`Drone ${d.id+1}`;
                if(links.dataset.order!==order){
                    links.dataset.order=order;links.replaceChildren();
                    for(const letter of new Set(order)){
                        const meta=droneFxByLetter.get(letter);
                        const holder=document.createElement('span');
                        if(!meta){
                            holder.style.cssText='color:#f66;white-space:nowrap;margin-right:8px';
                            holder.dataset.droneFxUnavailable=letter;
                            const toggle=document.createElement('input');toggle.type='checkbox';toggle.disabled=true;
                            toggle.setAttribute('aria-label',`${letter} is not available on drones`);
                            const link=document.createElement('button');link.type='button';link.className='effect-link';link.textContent=letter;
                            link.disabled=true;link.style.cssText='color:inherit;text-decoration:none;border:0;background:transparent;padding:0;cursor:not-allowed;font:inherit';
                            link.title=`${letter} is not available for drone FX; its chain position is preserved`;
                            holder.append(toggle,link);links.append(holder);continue;
                        }
                        holder.style.cssText=`color:${meta.color};white-space:nowrap;margin-right:8px`;
                        const toggle=document.createElement('input');toggle.type='checkbox';toggle.dataset.droneFx=letter;
                        toggle.addEventListener('change',()=>droneFxRequest(d.id,meta,'enable',{enabled:toggle.checked}));
                        const link=document.createElement('button');link.type='button';link.className='effect-link';link.textContent=meta.toggle;
                        link.style.cssText='color:inherit;text-decoration:underline;border:0;background:transparent;padding:0;cursor:pointer;font:inherit';
                        link.dataset.droneFxLink=letter;link.title=`Open ${meta.name} controls for ${name}`;
                        link.addEventListener('click',()=>openDroneFx(d.id,letter,root));
                        holder.append(toggle,link);links.append(holder);
                    }
                }
                for(const toggle of links.querySelectorAll('[data-drone-fx]')){
                    const meta=droneFxByLetter.get(toggle.dataset.droneFx);if(!meta)continue;
                    toggle.checked=!!droneFxEntry(droneFxChain(d.id),meta)?.enabled;
                    const label=`Toggle ${meta.name} for ${name}`;
                    if(toggle.getAttribute?.('aria-label')!==label)toggle.setAttribute('aria-label',label);
                }
                for(const link of links.querySelectorAll('[data-drone-fx-link]')){
                    const meta=droneFxByLetter.get(link.dataset.droneFxLink);if(!meta)continue;
                    const label=`Go to ${meta.name} controls for ${name}`;
                    if(link.getAttribute?.('aria-label')!==label)link.setAttribute('aria-label',label);
                    if(link.title!==`Open ${meta.name} controls for ${name}`)link.title=`Open ${meta.name} controls for ${name}`;
                }
            };
            const slider = (key, label, minimum, maximum, step, value) =>
                `<div class="control-group"><label>${label} <span data-drone-value="${key}">${format(value)}</span></label><input type="range" data-drone-param="${key}" min="${minimum}" max="${maximum}" step="${step}" value="${value}" aria-label="${label}"></div>`;
            const select = (key, label, names, labels, value) =>
                `<label>${label} <select data-drone-select="${key}" aria-label="${label}">${names.map((name, i) => `<option value="${name}" ${i === Number(value) ? 'selected' : ''}>${labels ? labels[i] : name}</option>`).join('')}</select></label>`;
            const stepHtml = (d, index) => {
                const gate = Number(d.gates[index]) > 0.5, value = model.clamp(d.steps[index], 0, 1), velocity = model.clamp(d.vels[index], 0, 1);
                return `<div class="drone-step ${gate ? '' : 'muted'}" data-drone-step="${index}" tabindex="0" title="Step ${index + 1}: ${model.noteName(model.stepPitch(value))} | Drag ↕ note · Drag ↔ volume · Click gate | Shift+Wheel note · Ctrl+Wheel volume · Dbl-click reset">
                    <span class="ds-lbl">${model.noteName(model.stepPitch(value))}</span>
                    <div class="ds-pad"><div class="ds-vel" style="height:${Math.round(velocity * 100)}%;"></div><div class="ds-thumb" style="bottom:${Math.round(value * 100)}%;"></div></div>
                </div>`;
            };
            const cardHtml = d => {
                const p = d.params;
                const info = model.stateInfo(d.state);
                const rateOptions = [[1, '1/1'], [2, '1/2'], [3, '1/3 (T)'], [4, '1/4'], [6, '1/6 (T)'], [8, '1/8'], [12, '1/12 (T)'], [16, '1/16'], [24, '1/24 (T)'], [32, '1/32']];
                const chain = d.chain || {};
                const copyOptions = snapshot.drones.filter(o => o.id !== d.id).map(o => `<option value="${o.id}">D${o.id + 1}</option>`).join('');
                const unavailable = (label, what, extra = '') => `<button type="button" class="std-btn small" disabled title="${what} is not available in the native build" ${extra}>${label}</button>`;
                return `<div class="synth-instance-wrapper" id="drone-inst-${d.id}" data-drone="${d.id}" data-state="${info.state}" style="border:1px solid ${info.color};margin-bottom:5px;">
                    <div class="loop-header drone-track-header" data-drone-header role="button" tabindex="0" aria-label="Drone ${d.id + 1} start/stop" title="Click to start/stop drone ${d.id + 1}" style="background:rgba(0,20,20,.6);border-bottom:1px dashed ${info.color};cursor:pointer;">
                        <strong style="color:${info.color};font-size:12px;">[${d.id + 1}]</strong>
                        <input type="text" class="track-name" data-drone-name value="${escapeAttr(d.name)}" placeholder="Drone ${d.id + 1}" aria-label="Drone Name" style="border-color:${info.color};color:${info.color};">
                        <div class="track-signal-pair drone-signal">
                            <canvas data-drone-viz width="180" height="26" style="border-color:${info.color};" aria-label="Drone ${d.id + 1} waveform (not available)"></canvas>
                            <div data-drone-vu class="ascii-vu-meter" aria-label="Drone ${d.id + 1} output level (not available)"></div>
                        </div>
                        <span class="drone-track-state" data-drone-state style="color:${info.color};">${info.label}</span>
                    </div>
                    <div style="display:flex;flex-wrap:wrap;justify-content:space-between;gap:5px;background:#000500;padding:4px 8px;border-bottom:1px solid #222;">
                        <div style="display:flex;gap:4px;align-items:center;flex-wrap:wrap;">
                            <span style="font-size:9px;color:#888;font-weight:bold;">PRST:</span>
                            <select data-drone-preset style="width:85px;height:20px;font-size:9px;background:#000;color:#0f0;border:1px solid #333;" title="Recall a factory drone synth preset (synth parameters only; notes, chain and transport stay)" aria-label="Drone Preset"><option value="">-- PRESET --</option></select>
                            <button type="button" class="std-btn small" data-drone-export style="width:40px;height:20px;padding:0;" title="Save Dry/Wet WAV (wet at the chosen file, dry beside it as .dry.wav)">WAV</button>
                            <button type="button" class="std-btn small" data-drone-preset-save style="width:40px;height:20px;padding:0;" title="Save current drone synth parameters as a named user preset">SAVE</button>
                            <button type="button" class="std-btn small" data-drone-preset-load style="width:40px;height:20px;padding:0;" title="Load a saved user drone synth preset by name">LOAD</button>
                            <select data-drone-copy style="width:50px;height:20px;font-size:9px;background:#000;color:#ff0;border:1px solid #333;margin-left:2px;" aria-label="Complete copy from another drone"><option value="">&#8592; GET</option>${copyOptions}</select>
                            ${unavailable('MIDI', 'MIDI learn', 'style="width:35px;height:20px;margin-left:5px;"')}
                            ${unavailable('REC', 'Drone recording', 'style="width:35px;height:20px;"')}
                            <button type="button" id="droneSoloBtn_${d.id}" class="std-btn small" data-drone-solo="${d.id}" style="width:45px;height:20px;padding:0;line-height:1;" title="Solo drone ${d.id+1}" aria-label="Drone ${d.id+1} solo" aria-pressed="false">SOLO</button>
                            <label class="drone-header-rate" for="droneRate_${d.id}">RATE:
                                <select id="droneRate_${d.id}" data-drone-select="rate" aria-label="Drone Rate">${rateOptions.map(([r, label]) => `<option value="${r}" ${Number(p.rate) === r ? 'selected' : ''}>${label}</option>`).join('')}</select>
                            </label>
                        </div>
                        <div style="display:flex;gap:4px;align-items:center;flex-wrap:wrap;">
                            <span style="font-size:9px;color:#888;font-weight:bold;">LEN:</span>
                            <input type="number" min="1" max="64" data-drone-select="stepsCount" value="${d.stepsCount}" style="width:35px;font-size:9px;height:20px;background:#000;border:1px solid #444;color:#0f0;text-align:center;" aria-label="Steps Count">
                            <span style="font-size:9px;color:#888;font-weight:bold;margin-left:4px;">SCL:</span>
                            <select data-drone-select="scale" style="width:95px;height:20px;font-size:9px;background:#000;color:#0f0;border:1px solid #333;" aria-label="Scale">${model.scaleNames.map((name, i) => `<option value="${i}" ${Number(d.scale) === i ? 'selected' : ''}>${name}</option>`).join('')}</select>
                            <span style="font-size:9px;color:#888;font-weight:bold;margin-left:4px;">GEN:</span>
                            <select data-drone-rhythm style="width:70px;height:20px;font-size:9px;background:#000;color:#d400ff;border:1px solid #5500aa;" aria-label="Rhythm Generator">${model.rhythmNames.map(r => `<option value="${r}">${r}</option>`).join('')}</select>
                            <button type="button" class="std-btn btn-purple small" style="width:35px;height:20px;padding:0;" data-drone-generate>GO</button>
                            <button type="button" class="std-btn btn-blue small" style="width:35px;height:20px;padding:0;" data-drone-evolve>EVL</button>
                            <button type="button" class="std-btn btn-red small" style="width:35px;height:20px;padding:0;" data-drone-clear>CLR</button>
                        </div>
                    </div>
                    <div class="drone-grid">
                        <div class="knob-group"><h5>OSC MIX</h5>
                            ${select('osc1Type', 'Osc 1', model.waveNames, model.waveLabels, d.params.osc1Type)}
                            ${select('osc2Type', 'Osc 2', model.waveNames, model.waveLabels, d.params.osc2Type)}
                            ${select('subType', 'Sub', model.waveNames, model.waveLabels, d.params.subType)}
                            ${slider('volume', 'Level', 0, 2, 0.01, p.volume)}
                            ${slider('pan', 'Pan', -1, 1, 0.1, p.pan)}
                            ${slider('detune', 'Detune', 0, 50, 1, p.detune)}
                            ${slider('unison', 'Unisn', 0, 1, 0.01, p.unison)}
                            ${slider('subMix', 'Sub Osc', 0, 1, 0.01, p.subMix)}
                            ${slider('fmAmt', 'FM', 0, 5000, 10, p.fmAmt)}
                        </div>
                        <div class="knob-group"><h5>VCF</h5>
                            ${select('filterType', 'Type', model.filterNames, model.filterLabels, d.params.filterType)}
                            ${slider('drive', 'Drive', 0, 100, 1, p.drive)}
                            ${slider('cutoff', 'Cutoff', 20, 20000, 10, p.cutoff)}
                            ${slider('res', 'Res', 0, 30, 1, p.res)}
                            ${slider('envMod', 'Env Mod', -5000, 10000, 10, p.envMod)}
                            ${slider('punch', 'Punch', 0, 1000, 10, p.punch)}
                        </div>
                        <div class="knob-group"><h5>LFO / MOD</h5>
                            ${slider('lfoRate', 'LFO Rate', 0, 50, 0.01, p.lfoRate)}
                            ${slider('lfoDepth', 'LFO Dpth', 0, 5000, 10, p.lfoDepth)}
                            ${slider('vibratoRate', 'Vib Rate', 0.1, 20, 0.1, p.vibratoRate)}
                            ${slider('vibratoDepth', 'Vib Dpth', 0, 100, 1, p.vibratoDepth)}
                            ${slider('glide', 'Glide', 0, 1, 0.01, p.glide)}
                        </div>
                        <div class="knob-group"><h5>ADSR</h5>
                            ${select('noiseType', 'Noise', model.noiseNames, model.noiseLabels, d.params.noiseType)}
                            ${slider('noiseMix', 'Noise', 0, 1, 0.01, p.noiseMix)}
                            ${slider('attack', 'Attack', 0.001, 2, 0.001, p.attack)}
                            ${slider('decay', 'Decay', 0.001, 5, 0.001, p.decay)}
                            ${slider('sustain', 'Sustain', 0, 1, 0.01, p.sustain)}
                            ${slider('release', 'Release', 0.001, 5, 0.001, p.release)}
                        </div>
                    </div>
                    <div class="drone-seq-row" data-drone-steps>${Array.from({ length: d.stepsCount }, (_, i) => stepHtml(d, i)).join('')}</div>
                    <div style="display:flex;align-items:center;gap:5px;margin:4px 0 2px;border-top:1px dashed #333;padding-top:4px;flex-wrap:wrap;">
                        <button type="button" data-drone-fx-link style="font-size:10px;font-weight:bold;color:#0ff;cursor:pointer;text-decoration:underline;" title="Go to FX Controls">FX CHAIN:</button>
                        <select data-drone-chain-preset style="font-size:10px;width:80px;" aria-label="Drone FX Chain Preset" title="Load chain order only; keep current effect settings"><option value="">-- CHAIN --</option></select>
                        <input type="text" data-drone-chain value="${escapeAttr(d.signalChain)}" style="width:110px;font-size:10px;font-family:monospace;background:#000;color:#0ff;border:1px solid #044;" aria-label="Manual FX Chain">
                        <div data-drone-fx-links style="display:flex;flex-wrap:wrap;gap:5px;flex-basis:100%"></div>
                    </div>
                </div>`;
            };
            const bindCard = (d, root) => {
                const id = d.id;
                const header = root.querySelector('[data-drone-header]');
                const activate = () => togglePlay(id);
                // The reference header gesture is the start/stop action. Nested
                // name/preset/step/FX controls keep their own ownership.
                header.addEventListener('click', event => {
                    if (event.target.closest?.('input,select,button,textarea,a,label')) return;
                    activate();
                });
                header.addEventListener('keydown', event => {
                    if (event.target !== header) return;
                    if (event.key === 'Enter' || event.key === ' ') { event.preventDefault(); activate(); }
                });
                const name = root.querySelector('[data-drone-name]');
                name.addEventListener('click', event => event.stopPropagation());
                name.addEventListener('keydown', event => { if (event.key === 'Enter') name.blur(); event.stopPropagation(); });
                name.addEventListener('change', () => send({ action: 'name', id, value: name.value }));
                root.querySelector('[data-drone-fx-link]').addEventListener('click', () => {
                    openDroneFx(id, undefined, root);
                });
                root.querySelectorAll('[data-drone-param]').forEach(input => {
                    input.addEventListener('input', () => {
                        const target = current(id); const key = input.dataset.droneParam;
                        if (target) target.params[key] = Number(input.value);
                        const out = root.querySelector(`[data-drone-value="${key}"]`); if (out) out.textContent = format(input.value);
                        send({ action: 'param', id, key, value: Number(input.value) });
                    });
                });
                root.querySelectorAll('[data-drone-select]').forEach(control => {
                    control.addEventListener('change', () => {
                        const key = control.dataset.droneSelect;
                        const enumKey = ['osc1Type', 'osc2Type', 'subType', 'noiseType', 'filterType'].includes(key);
                        const value = enumKey ? control.selectedIndex : (['rate', 'scale', 'stepsCount'].includes(key) ? Number(control.value) : control.value);
                        send({ action: 'param', id, key, value });
                    });
                });
                root.querySelector('[data-drone-generate]').addEventListener('click', () => send({ action: 'generate', id, rhythm: root.querySelector('[data-drone-rhythm]').value }));
                root.querySelector('[data-drone-evolve]').addEventListener('click', () => send({ action: 'evolve', id }));
                root.querySelector('[data-drone-clear]').addEventListener('click', () => send({ action: 'clear', id }));
                const solo = root.querySelector('[data-drone-solo]');
                if (solo) solo.addEventListener('click', event => { event.preventDefault(); event.stopPropagation(); toggleSolo(id); });
                root.querySelector('[data-drone-copy]').addEventListener('change', event => {
                    const source = Number(event.target.value);
                    if (Number.isInteger(source)) send(model.copyRequest(source, id));
                    event.target.value = '';
                });
                root.querySelector('[data-drone-export]').addEventListener('click', event => {
                    event.preventDefault();
                    event.stopPropagation();
                    requestDroneExport(id);
                });
                root.querySelector('[data-drone-chain]').addEventListener('change', event => send({ action: 'chainSet', id, order: event.target.value.toUpperCase() }));
                const chainPreset = root.querySelector('[data-drone-chain-preset]');
                chainPreset.addEventListener('change', event => {
                    const select = event.target;
                    const value = select.value;
                    select.value = '';
                    if (value) applyDroneChainPreset(id, value);
                });
                const preset = root.querySelector('[data-drone-preset]');
                preset.addEventListener('change', event => {
                    const select = event.target;
                    const value = select.value;
                    if (!value) {
                        if (currentPresetName(id)) {
                            const result = clearDroneSynthPreset(id);
                            result.then(reply => {
                                if (!reply?.ok && select.value === '') select.value = currentPresetName(id);
                            });
                        } else select.value = '';
                        return;
                    }
                    const result = applyDroneSynthPreset(id, value);
                    result.then(reply => {
                        if (!reply?.ok && select.value === value) select.value = currentPresetName(id);
                    });
                });
                root.querySelector('[data-drone-preset-save]').addEventListener('click', () => {
                    promptSaveDroneSynthPreset(id);
                });
                root.querySelector('[data-drone-preset-load]').addEventListener('click', () => {
                    promptLoadDroneSynthPreset(id);
                });
                const steps = root.querySelector('[data-drone-steps]');
                const drag = { active: null };
                steps.addEventListener('pointerdown', event => {
                    const pad = event.target.closest?.('[data-drone-step]'); if (!pad) return;
                    const target = current(id); if (!target) return;
                    const index = Number(pad.dataset.droneStep); const box = pad.querySelector('.ds-pad')?.getBoundingClientRect();
                    if (!box) return;
                    drag.active = { id, index, pointerId: event.pointerId, startX: event.clientX, startY: event.clientY, startPitch: Number(target.steps[index]), startVelocity: Number(target.vels[index]), width: Math.max(20, box.width), height: Math.max(20, box.height), axis: null, last: '' };
                    try { pad.setPointerCapture(event.pointerId); } catch (e) {}
                    try { pad.focus({ preventScroll: true }); } catch (e) {}
                    event.preventDefault();
                });
                steps.addEventListener('pointermove', event => {
                    const state = drag.active; if (!state || state.pointerId !== event.pointerId) return;
                    const edit = model.dragValue(state, event.clientX - state.startX, event.clientY - state.startY);
                    if (!edit) return;
                    const key = edit.field + Math.round(edit.value * 20);
                    if (key === state.last) return;
                    state.last = key;
                    const target = current(id);
                    if (target) { if (edit.field === 'pitch') target.steps[state.index] = edit.value; else target.vels[state.index] = edit.value; }
                    const element = steps.querySelector(`[data-drone-step="${state.index}"]`);
                    if (element) {
                        if (edit.field === 'pitch') {
                            element.querySelector('.ds-thumb').style.bottom = (edit.value * 100) + '%';
                            element.querySelector('.ds-lbl').textContent = model.noteName(model.stepPitch(edit.value));
                        } else element.querySelector('.ds-vel').style.height = (edit.value * 100) + '%';
                    }
                    send({ action: 'step', id, index: state.index, field: edit.field, value: edit.value });
                });
                const endDrag = (event, cancelled) => {
                    const state = drag.active; if (!state || state.pointerId !== event.pointerId) return;
                    drag.active = null;
                    const moved = Math.max(Math.abs(event.clientX - state.startX), Math.abs(event.clientY - state.startY));
                    if (!cancelled && moved < 6) send({ action: 'step', id, index: state.index, field: 'gate', value: Number(current(id)?.gates[state.index]) > 0.5 ? 0 : 1 });
                };
                steps.addEventListener('pointerup', event => endDrag(event, false));
                steps.addEventListener('pointercancel', event => endDrag(event, true));
                steps.addEventListener('wheel', event => {
                    const pad = event.target.closest?.('[data-drone-step]'); if (!pad) return;
                    const target = current(id); if (!target) return;
                    const index = Number(pad.dataset.droneStep);
                    const delta = event.deltaY || event.deltaX;
                    const element = steps.querySelector(`[data-drone-step="${index}"]`);
                    if (event.shiftKey) {
                        event.preventDefault();
                        const step = event.ctrlKey ? 1 / 96 : 1 / 24;
                        const value = model.clamp(Number(target.steps[index]) + (delta < 0 ? step : -step), 0, 1);
                        target.steps[index] = value;
                        if (element) { element.querySelector('.ds-thumb').style.bottom = (value * 100) + '%'; element.querySelector('.ds-lbl').textContent = model.noteName(model.stepPitch(value)); }
                        send({ action: 'step', id, index, field: 'pitch', value });
                    } else if (event.ctrlKey) {
                        event.preventDefault();
                        const value = model.clamp(Number(target.vels[index]) + (delta < 0 ? 0.05 : -0.05), 0, 1);
                        target.vels[index] = value;
                        if (element) element.querySelector('.ds-vel').style.height = (value * 100) + '%';
                        send({ action: 'step', id, index, field: 'velocity', value });
                    }
                }, { passive: false });
                steps.addEventListener('dblclick', event => {
                    const pad = event.target.closest?.('[data-drone-step]'); if (!pad) return;
                    const index = Number(pad.dataset.droneStep), target = current(id);
                    if (!target) return;
                    target.steps[index] = 0.5;
                    target.vels[index] = 1;
                    const element = steps.querySelector(`[data-drone-step="${index}"]`);
                    if (element) {
                        element.querySelector('.ds-thumb').style.bottom = '50%';
                        element.querySelector('.ds-vel').style.height = '100%';
                        element.querySelector('.ds-lbl').textContent = model.noteName(model.stepPitch(0.5));
                    }
                    send({ action: 'step', id, index, field: 'pitch', value: 0.5 });
                    send({ action: 'step', id, index, field: 'velocity', value: 1 });
                });
                steps.addEventListener('keydown', event => {
                    const pad = event.target.closest?.('[data-drone-step]'); if (!pad) return;
                    const target = current(id); if (!target) return;
                    const index = Number(pad.dataset.droneStep);
                    const key = event.key;
                    if (!['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', ' ', 'Enter'].includes(key)) return;
                    event.preventDefault();
                    if (key === ' ' || key === 'Enter') send({ action: 'step', id, index, field: 'gate', value: Number(target.gates[index]) > 0.5 ? 0 : 1 });
                    else if (key === 'ArrowUp' || key === 'ArrowDown') send({ action: 'step', id, index, field: 'pitch', value: model.clamp(Number(target.steps[index]) + (key === 'ArrowUp' ? 1 / 24 : -1 / 24), 0, 1) });
                    else send({ action: 'step', id, index, field: 'velocity', value: model.clamp(Number(target.vels[index]) + (key === 'ArrowRight' ? 0.05 : -0.05), 0, 1) });
                });
                return { id, root, name, header, state: root.querySelector('[data-drone-state]'), chain: root.querySelector('[data-drone-chain]'), chainPreset, preset, steps, drag, stepCount: d.stepsCount, solo: root.querySelector('[data-drone-solo]') };
            };
            const rebuild = list => {
                entries.length = 0;
                if(container){
                    container.innerHTML = '';
                    for (const d of list) {
                        const holder = document.createElement('div'); holder.innerHTML = cardHtml(d);
                        const root = holder.firstElementChild; container.appendChild(root);
                        entries.push(bindCard(d, root));
                    }
                }
                builtCount = list.length;
            };
            const refresh = () => {
                const list = snapshot?.drones; if (!list) return;
                for(const [id,scope]of fxScopes)if(!list.some(d=>d.id===id)){
                    for(const panel of scope.panels.values())panel.destroy?.();
                    scope.mount.remove();fxScopes.delete(id);fxReplies.delete(id);fxQueues.delete(id);fxReturnRoots.delete(id);equalizer.unregisterScope(`drone-${id}`);
                }
                if (!container) return;
                if (list.length !== builtCount) rebuild(list);
                const userPresetRevision=snapshot?.droneUserPresetRevision;
                if(typeof userPresetRevision==='number'&&Number.isSafeInteger(userPresetRevision)&&userPresetRevision>=0)
                    noteUserPresetRevision(snapshot?.generation,userPresetRevision);
                const presetCatalog = droneChainPresetCatalog(snapshot);
                const synthPresetCatalog = droneSynthPresetCatalog(snapshot);
                const synthPresetCatalogKey = JSON.stringify(synthPresetCatalog.map(entry=>[entry.value,entry.label,entry.title,entry.available]));
                list.forEach((d, i) => {
                    const entry = entries[i]; if (!entry || entry.id !== d.id) return;
                    const snapshotRevision=snapshot?.droneParamRevisions?.[d.id];
                    if(typeof snapshotRevision==='number')noteParamRevision(d.id,snapshot?.generation,snapshotRevision);
                    entry.root.dataset.droneParamRevision=typeof snapshotRevision==='number'?String(snapshotRevision):'';
                    entry.root.dataset.droneUserPresetRevision=typeof userPresetRevision==='number'?String(userPresetRevision):'';
                    const p = d.params;
                    if (document.activeElement !== entry.name) entry.name.value = d.name;
                    const info = model.stateInfo(d.state);
                    entry.state.textContent = info.label;
                    entry.state.style.color = info.color;
                    entry.header.style.borderBottomColor = info.color;
                    const key = entry.header.querySelector('strong'); if (key) key.style.color = info.color;
                    entry.name.style.borderColor = info.color; entry.name.style.color = info.color;
                    entry.root.dataset.state = info.state;
                    entry.root.style.borderColor = info.color;
                    entry.root.style.boxShadow = info.state === 'playing' ? `0 0 4px ${info.color}` : 'none';
                    entry.root.querySelectorAll('[data-drone-param]').forEach(input => {
                        const key = input.dataset.droneParam;
                        if (document.activeElement !== input) { input.value = p[key]; const out = entry.root.querySelector(`[data-drone-value="${key}"]`); if (out) out.textContent = format(p[key]); }
                    });
                    entry.root.querySelectorAll('[data-drone-select]').forEach(control => {
                        const key = control.dataset.droneSelect;
                        if (document.activeElement === control) return;
                        if (['osc1Type', 'osc2Type', 'subType', 'noiseType', 'filterType'].includes(key)) control.selectedIndex = Number(p[key]);
                        else if (key === 'scale') control.value = d.scale;
                        else if (key === 'stepsCount') control.value = d.stepsCount;
                        else control.value = p[key];
                    });
                    if (document.activeElement !== entry.chain) entry.chain.value = d.signalChain || '';
                    if (entry.solo) {
                        const soloed = !!d.solo;
                        entry.solo.disabled = !enabled();
                        entry.solo.classList.toggle('btn-yellow', soloed);
                        entry.solo.setAttribute('aria-pressed', String(soloed));
                    }
                    syncDroneChainPresetOptions(entry.chainPreset, presetCatalog);
                    syncDroneSynthPresetOptions(entry.preset, synthPresetCatalog, d.synthPreset, synthPresetCatalogKey);
                    renderDroneFx(d);renderDroneLinks(d,entry.root);
                    if (entry.stepCount !== d.stepsCount) {
                        entry.steps.innerHTML = Array.from({ length: d.stepsCount }, (_, n) => stepHtml(d, n)).join('');
                        entry.stepCount = d.stepsCount;
                    } else {
                        for (let n = 0; n < d.stepsCount; ++n) {
                            if (entry.drag?.active && entry.drag.active.index === n) continue;
                            const element = entry.steps.querySelector(`[data-drone-step="${n}"]`); if (!element) continue;
                            const value = model.clamp(d.steps[n], 0, 1), velocity = model.clamp(d.vels[n], 0, 1), gate = Number(d.gates[n]) > 0.5;
                            element.classList.toggle('muted', !gate);
                            element.querySelector('.ds-thumb').style.bottom = (value * 100) + '%';
                            element.querySelector('.ds-vel').style.height = (velocity * 100) + '%';
                            element.querySelector('.ds-lbl').textContent = model.noteName(model.stepPitch(value));
                        }
                    }
                });
            };
            return { refresh, request:send, togglePlay, setVolume, toggleMute, toggleSolo, renderLinks:renderDroneLinks, openFx:openDroneFx };
        }
        const droneUi = createDroneUi();
        // Reference sampler pads (resources/ui/Modules/loopTracks.js markup)
        // bound to the one native sampler owner. The pads are presentation only:
        // every action is the shared 'sampler' request the CLI also uses.
        function createSamplerUi() {
            const container = document.getElementById('samplers-content');
            const pads = [];
            const notices = new Map();
            const NOTICE_MS = 4000;
            let lastChooser = '';
            let built = false;
            const drawWaveform = (id, sampler) => {
                const canvas = document.getElementById(`samp-wave-${id}`);
                if (!canvas) return;
                const context = canvas.getContext('2d');
                const width = canvas.width, height = canvas.height;
                context.clearRect(0, 0, width, height);
                const peaks = sampler.waveformPeaks || [];
                if (!peaks.length) return;
                context.fillStyle = window.AionSamplerMeta(sampler).color;
                for (let x = 0; x < width; ++x) {
                    const index = Math.floor(x / width * peaks.length);
                    const magnitude = Math.max(0, Math.min(1, Number(peaks[index]) || 0));
                    const bar = Math.max(1, magnitude * height);
                    context.fillRect(x, (height - bar) / 2, 1, bar);
                }
            };
            const request = async (payload, id) => {
                if (!enabled()) { notify('Audio is not ready'); return null; }
                error = '';
                try {
                    const reply = await rpc({ operation: 'sampler', generation: snapshot.generation,
                        expiresAt: Date.now() + 3000, ...payload });
                    if (!reply.ok) throw Error(reply.error || 'Sampler action unavailable');
                    return reply;
                } catch (e) { notify(e.message); return null; }
            };
            // One shared sampler command owner for the main pads, LIVE cards and
            // LIVE mixer strips. No second state model or optimistic copy exists.
            const togglePlay = id => {
                const sampler = snapshot?.samplers?.[id];
                if (!sampler?.hasClip) return null;
                return request({ action: 'toggle', id });
            };
            const commands = {
                request,
                togglePlay,
                setVolume: (id, value) => request({ action: 'volume', id, value }),
                setParameter: (id, parameter, value) => request({ action: parameter, id, value }),
                toggleMute: id => request({ action: 'mute', id }),
                toggleSolo: id => request({ action: 'solo', id }),
                toggleLoop: id => request({ action: 'loop', id }),
                reverse: id => request({ action: 'reverse', id }),
                normalize: id => request({ action: 'normalize', id }),
                choose: id => request({ action: 'choose', id })
            };
            if (!container) return { ...commands, refresh: () => {} };
            // Native sampler regular FX chain: revisit the shared regular panels
            // through an isolated per-sampler target adapter. No browser DSP,
            // no sampler-only widget catalog and no cross-target state sharing.
            const samplerFxBaseCatalog = () => Array.isArray(window.AionEffectCatalog) && window.AionEffectCatalog.length
                ? window.AionEffectCatalog
                : [
                    {key:'eq',letter:'Q',name:'EQ',panel:'AionEqualizerPanel',toggle:'eQ',color:'#4fd'},
                    {key:'compressor',letter:'C',name:'Compressor',panel:'AionCompressorPanel',toggle:'Comp',color:'lightgreen'},
                    {key:'delay',letter:'D',name:'Delay',panel:'AionDelayPanel',toggle:'Dlay',color:'green'},
                    {key:'drive',letter:'T',name:'Distortion',panel:'AionDrivePanel',toggle:'disTr',color:'yellow'},
                    {key:'fuzz',letter:'F',name:'Fuzz',panel:'AionDrivePanel',toggle:'Fuzz',color:'orange'},
                    {key:'reverb',letter:'B',name:'Reverb',panel:'AionReverbPanel',toggle:'revB',color:'lightblue'},
                    {key:'dusk',letter:'K',name:'Dusk',panel:'AionDuskPanel',toggle:'dusK',color:'SlateBlue'},
                    {key:'zigZ',letter:'Z',name:'ZigZ',panel:'AionZigZPanel',toggle:'zigZ',color:'#ff00ff'},
                    {key:'griz',letter:'G',name:'Griz',panel:'AionGrizPanel',toggle:'Griz',color:'gray'}
                ];
            let samplerFxCatalog = [];
            const rebuildSamplerFxCatalog = () => {
                samplerFxCatalog = samplerFxBaseCatalog().filter(meta => 'QCDTFBKZG'.includes(meta.letter))
                    .map(meta => ({...meta, panelKey:meta.key}));
                if (!samplerFxCatalog.some(meta => meta.letter === 'O'))
                    samplerFxCatalog.push({key:'overdrive', letter:'O', name:'Overdrive',
                        panelKey:'drive', toggle:'Odrv', color:'red'});
            };
            rebuildSamplerFxCatalog();
            const samplerFxByLetter = new Map();
            for (const meta of samplerFxCatalog) samplerFxByLetter.set(meta.letter, meta);
            const reverbPresetNames = ['small','studio','medium','large','hall','plate','bright-plate','spring','cathedral','washed-out','tight-drum','ambient-cloud','dark-cave','dub-space','vocal-room','garage','shimmer-hall'];
            const fxScopes = new Map(), fxReplies = new Map(), fxQueues = new Map();
            const sameSamplerChain = (left, right) => JSON.stringify(left ?? null) === JSON.stringify(right ?? null);
            const samplerChainView = id => {
                const model = snapshot?.samplers?.[id];
                const snapChain = model?.chain ?? null, snapRevision = Number(model?.chainRevision ?? 0);
                const reply = fxReplies.get(id);
                if (!reply) return {chain: snapChain, revision: snapRevision};
                if (reply.generation !== snapshot?.generation) {
                    fxReplies.delete(id); return {chain: snapChain, revision: snapRevision};
                }
                if (sameSamplerChain(snapChain, reply.chain) && snapRevision === reply.revision) {
                    fxReplies.delete(id); return {chain: snapChain, revision: snapRevision};
                }
                if (sameSamplerChain(snapChain, reply.base)) return {chain: reply.chain, revision: reply.revision};
                fxReplies.delete(id); return {chain: snapChain, revision: snapRevision};
            };
            const cacheSamplerFxReply = (id, generation, reply) => {
                if (reply?.chain && Number.isSafeInteger(reply.chainRevision)) {
                    const prior = fxReplies.get(id), snapChain = snapshot?.samplers?.[id]?.chain ?? null;
                    const base = prior && prior.generation === generation && sameSamplerChain(snapChain, prior.base)
                        ? prior.base : snapChain;
                    fxReplies.set(id, {generation, chain: reply.chain, revision: reply.chainRevision, base});
                }
            };
            const samplerFxRequest = (id, build) => {
                const generation = snapshot?.generation;
                const pending = (fxQueues.get(id) || Promise.resolve()).then(async () => {
                    if (!alive || snapshot?.generation !== generation) throw Error('Sampler session changed; retry the edit');
                    const expected = samplerChainView(id).revision;
                    const read = await rpc({operation:'sampler', action:'chainGet', id,
                        generation, expiresAt: Date.now() + 3000});
                    if (!read?.ok || !Number.isSafeInteger(read.chainRevision)
                        || (expected !== undefined && read.chainRevision !== expected)) {
                        if (expected !== undefined) fxReplies.delete(id);
                        throw Error(read?.error || 'Sampler FX changed; retry the edit');
                    }
                    const fields = typeof build === 'function' ? build(read.chain, read.chainRevision) : build;
                    if (!fields) throw Error('Sampler FX edit unavailable');
                    if (!alive || snapshot?.generation !== generation) throw Error('Sampler session changed; retry the edit');
                    const reply = await rpc({operation:'sampler', id, expectedRevision:read.chainRevision,
                        generation, expiresAt: Date.now() + 3000, ...fields});
                    if (!reply?.ok) throw Error(reply?.error || 'Sampler FX edit failed');
                    cacheSamplerFxReply(id, generation, reply);
                    return reply;
                }).catch(error => {notify(error.message); return {ok:false, error:error.message};});
                fxQueues.set(id, pending);
                return pending;
            };
            const samplerFxEntry = (chain, meta) => {
                if (!chain || !meta) return null;
                if ('TOF'.includes(meta.letter)) return chain?.drives?.[{T:0, O:1, F:2}[meta.letter]];
                return chain?.[meta.key === 'eq' ? 'equalizer' : meta.key];
            };
            const samplerFxSchema = meta => {
                if (!meta) return null;
                if (meta.letter === 'B') return {names:['volume','mix','duration','decay','damp','predelay'], presets:reverbPresetNames};
                return window.AionEffectUiSchemas?.[{T:'distortion', O:'overdrive', F:'fuzz'}[meta.letter] || meta.key];
            };
            const samplerFxTargetState = (id, meta, s) => {
                const chain = s?.samplers?.[id]?.chain, entry = samplerFxEntry(chain, meta);
                if (!entry) return null;
                if (meta.letter === 'B') {
                    const names = ['volume','mix','duration','decay','damp','predelay'];
                    const values = Object.fromEntries(names.map((name, index) => [name, Number(entry.values?.[index] ?? 0)]));
                    const presetIndex = Number(entry.preset ?? 0);
                    return {enabled:!!entry.enabled, engine:'convolution',
                        preset:presetIndex > 0 ? reverbPresetNames[presetIndex - 1] || '' : '', values, plate:{}};
                }
                const schema = samplerFxSchema(meta);
                if (!schema || !Array.isArray(schema.names) || !Array.isArray(entry.values)) return null;
                const values = Object.fromEntries(schema.names.map((name, position) => {
                    const index = samplerFxIndex(schema, position, entry.values.length);
                    return [name, index < 0 ? 0 : Number(entry.values[index])];
                }));
                const presetIndex = Number(entry.preset ?? 0);
                const preset = Array.isArray(schema.presets) ? (presetIndex > 0 ? schema.presets[presetIndex - 1] || '' : '') : '';
                return {...entry, preset, values};
            };
            const samplerFxIndex = (schema, position, length) => {
                if (!schema || !Array.isArray(schema.names) || position < 0 || position >= schema.names.length) return -1;
                const index = Array.isArray(schema.indices) ? schema.indices[position] : position;
                return Number.isInteger(index) && index >= 0 && index < length ? index : -1;
            };
            const samplerEffectRequest = (id, meta, action, data = {}) => samplerFxRequest(id, chain => {
                const entry = samplerFxEntry(chain, meta);
                if (!entry) throw Error('Sampler effect controls are not ready');
                const request = {action:'chainSet', effect:meta.letter === 'B' ? 'reverb' : (meta.key === 'eq' ? 'equalizer' : meta.key)};
                if ('TOF'.includes(meta.letter)) { request.effect = 'drive'; request.index = {T:0, O:1, F:2}[meta.letter]; }
                if (action === 'toggle') request.enabled = !entry.enabled;
                else if (action === 'enable') request.enabled = !!data.enabled;
                else if (action === 'reset') request.reset = true;
                else if (action === 'repeats') { request.repeatMode = data.repeatMode; request.repeatCount = data.repeatCount; }
                else if (action === 'preset') {
                    const schema = samplerFxSchema(meta);
                    if (!schema || !Array.isArray(schema.presets)) throw Error('Sampler effect controls are not ready');
                    if (meta.letter === 'B') {
                        const name = String(data.preset ?? '');
                        if (!schema.presets.includes(name)) throw Error('Unknown sampler reverb preset');
                        request.preset = name;
                    } else {
                        const index = schema.presets.indexOf(data.preset);
                        if (index < 0) throw Error('Unknown sampler effect preset');
                        request.preset = index + 1;
                    }
                } else if (action === 'set') {
                    const schema = samplerFxSchema(meta);
                    if (!schema || !Array.isArray(schema.names) || !Array.isArray(entry.values)) throw Error('Sampler effect controls are not ready');
                    const values = [...entry.values];
                    const patch = data.values || (data.parameter !== undefined ? {[data.parameter]:Number(data.value)} : {});
                    for (const [key, value] of Object.entries(patch)) {
                        const position = schema.names.indexOf(key), index = samplerFxIndex(schema, position, values.length);
                        if (index < 0 || !Number.isFinite(Number(value))) throw Error('Invalid sampler effect parameter');
                        values[index] = Number(value);
                    }
                    request.values = values;
                } else if (action === 'width') {
                    const band = Number(data.band), edge = Number(data.edge);
                    if (!Number.isInteger(band) || band < 1 || band > 6 || !Number.isFinite(edge))
                        throw Error('Invalid sampler EQ bandwidth edit');
                    request.width = {band, edge};
                } else if (action === 'engine') {
                    if (String(data.engine) !== 'convolution') throw Error('Sampler reverb supports convolution engine only');
                    request.engine = 'convolution';
                } else throw Error('Unknown sampler effect action');
                return request;
            });
            const samplerFxTarget = (id, meta, mount) => ({
                kind:'sampler', key:meta.key, document, mount,
                id:name => `native-sampler-${id}-${meta.letter}-${name}`,
                variant:{name:{T:'distortion', O:'overdrive', F:'fuzz'}[meta.letter], code:meta.letter, color:meta.color},
                capabilities:{presets:true, exactRepeats:true, machineEngine:false},
                identity:s => `${s?.generation}:${id}`,
                label:() => `${snapshot?.samplers?.[id]?.name || `Sampler ${id + 1}`} — ${meta.name} (${meta.letter})`,
                state:s => samplerFxTargetState(id, meta, s),
                ready:s => !!s?.audioReady,
                curve:meta.key === 'eq' || meta.key === 'compressor'
                    ? () => rpc({operation:meta.key === 'eq' ? 'equalizer' : 'compressor', action:'curve', samplerId:id})
                    : undefined,
                dispatch:(action, data, key) => samplerEffectRequest(id, meta, action, data),
                dispatchCommand:request => samplerEffectRequest(id, meta, 'repeats', request),
                repeatOwner:s => {
                    if (!s?.audioReady) return null;
                    const chain = s?.samplers?.[id]?.chain;
                    return chain ? {track:id, epoch:JSON.stringify(chain)} : null;
                },
                toggle:element => samplerEffectRequest(id, meta, 'enable', {enabled:element.checked}),
                syncField:() => true
            });
            const renderSamplerFx = id => {
                const model = snapshot?.samplers?.[id];
                if (!model) return null;
                let scope = fxScopes.get(id);
                if (!scope) {
                    const mount = document.createElement('div');
                    mount.className = 'effects-grid';
                    mount.style.cssText = 'grid-column:1 / -1;display:none';
                    mount.dataset.fxScope = 'sampler';
                    mount.dataset.samplerId = String(id);
                    document.getElementById('fx-controls-container').append(mount);
                    const empty = document.createElement('p');
                    empty.textContent = 'No effects in chain';
                    mount.append(empty);
                    scope = {mount, empty, panels:new Map(), renderedOrder:null};
                    fxScopes.set(id, scope);
                }
                equalizer.registerScope(`sampler-${id}`, model.name || `Sampler ${id + 1}`, scope.mount);
                const order = String(model.signalChain ?? model.chain?.order ?? '');
                const letters = [...new Set(order)].filter(letter => samplerFxByLetter.has(letter));
                const emptyText = order && !letters.length ? 'No supported effects in this chain; unsupported positions are preserved' : 'No effects in chain';
                if (scope.empty.textContent !== emptyText) scope.empty.textContent = emptyText;
                let changed = false;
                for (const [letter, panel] of [...scope.panels]) if (!letters.includes(letter)) {
                    panel.destroy?.(); panel.module?.remove?.(); scope.panels.delete(letter); changed = true;
                }
                for (const letter of letters) {
                    const meta = samplerFxByLetter.get(letter);
                    let panel = scope.panels.get(letter);
                    if (!panel) {
                        const target = samplerFxTarget(id, meta, scope.mount);
                        panel = window.AionCreateEffectPanel({key:meta.panelKey || meta.key, target, rpc,
                            current:() => snapshot, notify});
                        if (panel.commandStarted || panel.commandSettled) {
                            target.dispatchCommand = request => {
                                panel.commandStarted?.(request);
                                return Promise.resolve(samplerEffectRequest(id, meta, 'repeats', request))
                                    .finally(() => panel.commandSettled?.(request));
                            };
                        }
                        scope.panels.set(letter, panel);
                        changed = true;
                    }
                    window.AionFxNavigation?.addReturn(panel.module,
                        () => document.getElementById(`sampler-track-${id}`),
                        `Return to ${model.name || `Sampler ${id + 1}`}`);
                }
                const renderedOrder = letters.join('');
                if (changed || scope.renderedOrder !== renderedOrder) {
                    for (const letter of letters) scope.mount.append(scope.panels.get(letter).module);
                    scope.renderedOrder = renderedOrder;
                }
                for (const letter of letters) scope.panels.get(letter).update();
                if (scope.empty.hidden !== (scope.panels.size > 0)) scope.empty.hidden = scope.panels.size > 0;
                return scope;
            };
            const openSamplerFx = (id, letter = null) => {
                const model = snapshot?.samplers?.[id];
                if (!model) return;
                const scope = renderSamplerFx(id);
                if (!scope || !equalizer.selectScope(`sampler-${id}`)) return;
                const order = String(model.signalChain ?? model.chain?.order ?? '');
                const first = [...new Set(order)].find(code => samplerFxByLetter.has(code)) || null;
                window.AionFxNavigation?.reveal(scope.panels.get(letter)?.module
                    || scope.panels.get(first)?.module || scope.mount);
            };
            const samplerChainPresetCatalog = () => {
                const entries = [], seen = new Set();
                const chainCodes = 'BVDTFOCKQAZGH';
                const canonical = order => {
                    const text = String(order ?? '').toUpperCase();
                    if (!text || text.length > 16) return false;
                    for (const letter of text) if (!chainCodes.includes(letter)) return false;
                    return new Set(text).size === text.length;
                };
                const unsupportedOf = order => [...new Set([...String(order).toUpperCase()].filter(letter =>
                    !samplerFxByLetter.has(letter) && chainCodes.includes(letter)))];
                const source = Array.isArray(snapshot?.chainPresets) ? snapshot.chainPresets : [];
                for (const preset of source) {
                    if (!preset || preset.kind === 'user' || preset.id != null) continue;
                    const name = String(preset.name ?? ''), order = String(preset.order ?? '').toUpperCase();
                    if (!name) continue;
                    const unsupported = unsupportedOf(order);
                    const reason = !canonical(order) ? 'unsupported chain order'
                        : (unsupported.length ? `unsupported effects ${unsupported.join('/')}` : '');
                    entries.push({kind:'factory', value:'factory:' + name, name, order, label:'[CHAIN] ' + name,
                        disabled:!!reason, title:reason ? `Unavailable on samplers: ${reason}` : `Chain order only: ${order}; keep current effect settings`});
                }
                const userSources = [];
                if (Array.isArray(snapshot?.mixer?.chainPresets)) userSources.push(...snapshot.mixer.chainPresets);
                for (const preset of source) if (preset && (preset.kind === 'user' || (preset.kind !== 'factory' && preset.id != null))) userSources.push(preset);
                for (const preset of userSources) {
                    if (!preset) continue;
                    const presetId = Number(preset.id), name = String(preset.name ?? ''), order = String(preset.order ?? '').toUpperCase();
                    if (!name || !Number.isInteger(presetId) || presetId < 1 || presetId > 0xfffffffe || seen.has(presetId)) continue;
                    seen.add(presetId);
                    const unsupported = unsupportedOf(order);
                    const reason = !canonical(order) ? 'chain needs repeated or unsupported letters'
                        : (unsupported.length ? `unsupported effects ${unsupported.join('/')}` : '');
                    entries.push({kind:'user', value:'user:' + presetId, id:presetId, name, order,
                        label:'[CHAIN] ' + name, disabled:!!reason,
                        title:reason ? `Unavailable on samplers: ${reason}` : `User chain preset: order only, keep effect settings (${order})`});
                }
                return entries;
            };
            const syncSamplerChainPresetSelect = select => {
                const entries = samplerChainPresetCatalog();
                const key = JSON.stringify(entries.map(entry => [entry.value, entry.label, entry.title, entry.disabled]));
                if (select.dataset.catalogKey !== key) {
                    select.dataset.catalogKey = key;
                    const placeholder = document.createElement('option');
                    placeholder.value = ''; placeholder.textContent = 'CHAIN PRESET';
                    select.replaceChildren(placeholder);
                    for (const entry of entries) {
                        const option = document.createElement('option');
                        option.value = entry.value; option.textContent = entry.label;
                        option.title = entry.title; option.disabled = entry.disabled;
                        select.append(option);
                    }
                }
                return entries;
            };
            const syncSamplerFullPresetSelect = select => {
                const source = Array.isArray(snapshot?.samplerFullPresets)
                    ? snapshot.samplerFullPresets
                    : (Array.isArray(snapshot?.fullPresets) ? snapshot.fullPresets.map(entry => ({
                        name: entry?.name, available: false, reason: 'Sampler full preset catalog unavailable'
                    })) : []);
                const list = source;
                const key = JSON.stringify(list.map(entry => [String(entry?.name ?? ''), !!entry?.available, String(entry?.reason ?? '')]));
                if (select.dataset.catalogKey !== key) {
                    select.dataset.catalogKey = key;
                    const placeholder = document.createElement('option');
                    placeholder.value = ''; placeholder.textContent = 'FULL PRESET';
                    select.replaceChildren(placeholder);
                    for (const entry of list) {
                        const name = String(entry?.name ?? '');
                        if (!name) continue;
                        const option = document.createElement('option');
                        option.value = name;
                        option.textContent = entry.available ? '[FULL] ' + name : '[FULL] ' + name + ' — unavailable';
                        option.disabled = !entry.available;
                        option.title = entry.available ? 'Load Complete Sampler FX Preset'
                            : String(entry.reason || 'Unavailable in this native build');
                        select.append(option);
                    }
                }
            };
            const renderSamplerFxLinks = (id, root, sampler) => {
                const container = root.querySelector(`[data-sampler-fx-links="${id}"]`);
                if (!container) return;
                const chain = sampler.chain ?? {};
                const order = String(sampler.signalChain ?? chain.order ?? '');
                const key = order;
                if (container.dataset.order !== key) {
                    container.dataset.order = key;
                    container.replaceChildren();
                    const addHolder = (letter, meta) => {
                        const holder = document.createElement('span');
                        holder.className = 'sampler-fx-link';
                        holder.style.cssText = 'white-space:nowrap';
                        const toggle = document.createElement('input');
                        toggle.type = 'checkbox';
                        toggle.dataset.samplerFx = letter === 'R' ? 'reverse' : letter;
                        const link = document.createElement('button');
                        link.type = 'button';
                        link.className = 'effect-link';
                        if (!meta) {
                            holder.style.color = '#f66';
                            holder.dataset.unavailable = 'true';
                            toggle.disabled = true;
                            toggle.setAttribute('aria-label', `${id} ${letter} is not available on samplers`);
                            toggle.title = `${letter} is not available for sampler FX; its chain position is preserved`;
                            link.textContent = letter;
                            link.disabled = true;
                            link.style.cssText = 'color:inherit;text-decoration:none;border:0;background:transparent;padding:0;cursor:not-allowed;font:inherit';
                            link.setAttribute('aria-label', `Sampler ${id + 1} ${letter} unavailable`);
                            holder.append(toggle, link);
                            container.append(holder);
                            return;
                        }
                        holder.style.color = meta.color;
                        holder.dataset.letter = letter;
                        holder.dataset.effectKey = meta.key;
                        toggle.dataset.letter = letter;
                        toggle.title = `Toggle ${meta.label || meta.toggle || meta.name}`;
                        link.textContent = meta.letter === 'R' ? 'Rvers' : (meta.toggle || meta.name);
                        link.style.cssText = 'color:inherit;text-decoration:underline;border:0;background:transparent;padding:0;cursor:pointer;font:inherit';
                        link.dataset.samplerFxLink = letter;
                        toggle.addEventListener('change', () => {
                            if (!enabled()) { renderSamplerFxLinks(id, root, snapshot?.samplers?.[id] || sampler); return; }
                            if (letter === 'R') samplerFxRequest(id, () => ({action:'chainSet', effect:'reverse', enabled:toggle.checked}));
                            else samplerEffectRequest(id, meta, 'enable', {enabled:toggle.checked});
                        });
                        link.addEventListener('click', event => {
                            event.stopPropagation();
                            if (letter === 'R') {
                                if (typeof toggle.focus === 'function') toggle.focus({preventScroll:true});
                                root.scrollIntoView?.({block:'nearest', behavior:'instant'});
                            } else openSamplerFx(id, letter);
                        });
                        holder.append(toggle, link);
                        container.append(holder);
                    };
                    addHolder('R', {letter:'R', name:'Reverse', label:'Reverse', toggle:'Rvers', color:'white'});
                    for (const letter of new Set(order)) addHolder(letter, samplerFxByLetter.get(letter) || null);
                }
                for (const holder of container.children) {
                    const toggle = holder.children[0], link = holder.children[1];
                    const letter = toggle?.dataset?.samplerFx;
                    if (!letter) continue;
                    const disabled = !snapshot?.audioReady;
                    toggle.disabled = disabled || holder.dataset.unavailable === 'true';
                    if (letter === 'reverse') {
                        toggle.checked = !!chain.reverse;
                        toggle.setAttribute('aria-label', `Sampler ${id + 1} chain Reverse`);
                        link.setAttribute('aria-label', `Sampler ${id + 1} chain Reverse`);
                        link.disabled = disabled;
                        continue;
                    }
                    const meta = samplerFxByLetter.get(letter);
                    if (!meta) continue;
                    const entry = samplerFxEntry(chain, meta);
                    toggle.checked = !!entry?.enabled;
                    toggle.dataset.placed = entry ? 'true' : 'false';
                    toggle.setAttribute('aria-label', `Sampler ${id + 1} ${meta.name} enabled`);
                    toggle.title = `Toggle ${meta.name}`;
                    link.disabled = disabled || !entry;
                    link.dataset.placed = entry ? 'true' : 'false';
                    link.title = entry ? `Go to ${meta.name} controls` : `${meta.name} is not in the sampler chain`;
                    link.setAttribute('aria-label', entry
                        ? `Go to Sampler ${id + 1} ${meta.name} controls`
                        : `Sampler ${id + 1} ${meta.name} is not in the FX chain`);
                }
            };
            const bindSamplerFx = id => {
                const root = document.getElementById(`sampler-track-${id}`);
                if (!root) return {};
                const toolbar = root.querySelector(`[data-sampler-fx-toolbar="${id}"]`);
                if (!toolbar) return {};
                const open = root.querySelector(`[data-sampler-fx-open="${id}"]`);
                const full = root.querySelector(`[data-sampler-full-preset="${id}"]`);
                const preset = root.querySelector(`[data-sampler-chain-preset="${id}"]`);
                const chain = root.querySelector(`[data-sampler-chain="${id}"]`);
                const mixin = root.querySelector(`[data-sampler-mixin-link="${id}"]`);
                open?.addEventListener('click', event => {event.stopPropagation(); openSamplerFx(id);});
                full?.addEventListener('click', event => event.stopPropagation());
                preset?.addEventListener('click', event => event.stopPropagation());
                full?.addEventListener('change', () => {
                    const value = full.value;
                    if (!value) return;
                    samplerFxRequest(id, () => ({action:'fullPreset', name:value})).then(() => {full.value = '';});
                });
                preset?.addEventListener('change', () => {
                    const value = preset.value;
                    if (!value) return;
                    const choice = samplerChainPresetCatalog().find(entry => entry.value === value);
                    if (!choice) { preset.value = ''; notify('Unknown sampler chain preset'); return; }
                    if (choice.disabled) { notify(choice.title); preset.value = ''; return; }
                    const fields = choice.kind === 'factory'
                        ? {action:'chainPreset', preset:choice.name}
                        : {action:'chainPresetById', presetId:choice.id};
                    samplerFxRequest(id, () => fields).then(() => {preset.value = '';});
                });
                chain?.addEventListener('click', event => event.stopPropagation());
                chain?.addEventListener('keydown', event => event.stopPropagation());
                chain?.addEventListener('keypress', event => event.stopPropagation());
                chain?.addEventListener('keyup', event => event.stopPropagation());
                chain?.addEventListener('change', event => {
                    event.stopPropagation();
                    const value = String(chain.value || '').trim().toUpperCase();
                    samplerFxRequest(id, () => ({action:'chainSet', order:value})).then(reply => {
                        if (!reply?.ok) chain.value = String(snapshot?.samplers?.[id]?.signalChain ?? '');
                    });
                });
                mixin?.addEventListener('click', event => {event.preventDefault(); event.stopPropagation(); document.getElementById('fxMixTimeSel')?.focus();});
                return {root, open, full, preset, chain, mixin};
            };
            const bindPad = id => {
                const root = document.getElementById(`sampler-track-${id}`);
                if (!root) return;
                const action = root.querySelector(`[data-sampler-action="${id}"]`);
                const load = root.querySelector(`[data-sampler-load="${id}"]`);
                const name = root.querySelector(`[data-sampler-name="${id}"]`);
                const mute = root.querySelector(`[data-sampler-mute="${id}"]`);
                const solo = root.querySelector(`[data-sampler-solo="${id}"]`);
                const loop = root.querySelector(`[data-sampler-loop="${id}"]`);
                const reverse = root.querySelector(`[data-sampler-reverse="${id}"]`);
                const normalize = root.querySelector(`[data-sampler-normalize="${id}"]`);
                const parameters = [...root.querySelectorAll('[data-sampler-param]')];
                const samplerFx = bindSamplerFx(id);
                action.addEventListener('click', () => request({ action: 'toggle', id }));
                load.addEventListener('click', async () => {
                    await request({ action: 'choose', id });
                });
                mute.addEventListener('click', () => request({ action: 'mute', id }));
                solo.addEventListener('click', () => request({ action: 'solo', id }));
                loop.addEventListener('click', () => request({ action: 'loop', id }));
                reverse.addEventListener('click', () => request({ action: 'reverse', id }));
                normalize.addEventListener('click', () => request({ action: 'normalize', id }));
                name.addEventListener('keydown', event => {
                    event.stopPropagation();
                    if (event.key === 'Enter') { event.preventDefault(); name.blur(); }
                });
                name.addEventListener('change', () => request({ action: 'name', id, value: name.value }));
                for (const input of parameters) {
                    const parameter = input.dataset.samplerParam;
                    const output = root.querySelector(`#samp_${parameter === 'volume' ? 'vol' : parameter === 'pan' ? 'pan' : 'spd'}_${id}`);
                    const apply = () => {
                        if (output) output.textContent = parameter === 'pan' ? input.value : Number(input.value).toFixed(2);
                        // Reference controls apply on oninput; coalesce the
                        // browser's duplicate change event at the same value.
                        if (input._samplerLastSent === input.value) return;
                        input._samplerLastSent = input.value;
                        const pending = request({ action: parameter, id, value: Number(input.value) });
                        if (pending) pending.then(reply => { if (!reply) input._samplerLastSent = null; });
                    };
                    input.addEventListener('input', apply);
                    input.addEventListener('change', apply);
                }
                pads[id] = { root, action, load, name, mute, solo, loop, reverse, normalize, parameters, fx: samplerFx };
            };
            const refresh = () => {
                const list = snapshot?.samplers;
                if (!list) return;
                if (!built) {
                    container.innerHTML = window.AionSamplerMarkup(list);
                    list.forEach((_, id) => bindPad(id));
                    built = true;
                }
                const chooserOpen = !!snapshot.samplerChooserOpen;
                const chooserId = Number(snapshot.samplerChooserId);
                const chooserStatus = typeof snapshot.samplerChooserStatus === 'string' ? snapshot.samplerChooserStatus : '';
                // A post-close LOAD result stays readable on its own pad for a
                // short notice, then the pad returns to its normal state label.
                // The shared global status is never overwritten by this notice.
                const key = `${chooserOpen ? 1 : 0}:${chooserId}:${chooserStatus}`;
                if (key !== lastChooser) {
                    const id = Number.isInteger(chooserId) && chooserId >= 0 && chooserId < list.length ? chooserId : -1;
                    if (id >= 0) {
                        if (!chooserStatus) notices.delete(id);
                        else notices.set(id, { text: chooserStatus, until: chooserOpen ? Infinity : Date.now() + NOTICE_MS });
                    }
                    if (!chooserStatus) notices.clear();
                    lastChooser = key;
                }
                const now = Date.now();
                for (const [id, notice] of notices) if (notice.until <= now) notices.delete(id);
                list.forEach((sampler, id) => {
                    const pad = pads[id];
                    if (!pad) return;
                    const meta = window.AionSamplerMeta(sampler);
                    pad.root.dataset.state = meta.state;
                    pad.root.style.setProperty('--sampler-color', meta.color);
                    pad.root.classList.toggle('is-muted', !!sampler.muted);
                    pad.root.classList.toggle('is-solo', !!sampler.solo);
                    const status = pad.root.querySelector('[data-sampler-status]');
                    const chooser = chooserOpen && chooserId === id ? chooserStatus : '';
                    const notice = notices.get(id);
                    const shownStatus = chooser || notice?.text || meta.label;
                    if (status && status.textContent !== shownStatus) status.textContent = shownStatus;
                    pad.action.textContent = meta.action;
                    pad.action.disabled = !meta.canPlay;
                    pad.action.setAttribute('aria-label', `${meta.action} sampler ${id + 1}`);
                    pad.action.setAttribute('aria-pressed', String(meta.active));
                    if (document.activeElement !== pad.name) pad.name.value = sampler.name;
                    const duration = pad.root.querySelector('[data-sampler-duration]');
                    if (duration) duration.textContent = meta.duration > 0 ? `${meta.duration.toFixed(2)} SEC` : 'NO SAMPLE';
                    const badge = pad.root.querySelector('[data-sampler-loop-badge]');
                    if (badge) badge.hidden = !sampler.looping;
                    pad.mute.classList.toggle('is-active', !!sampler.muted);
                    pad.mute.setAttribute('aria-pressed', String(!!sampler.muted));
                    pad.mute.textContent = sampler.muted ? 'UNMUTE' : 'MUTE';
                    pad.solo.classList.toggle('is-active', !!sampler.solo);
                    pad.solo.setAttribute('aria-pressed', String(!!sampler.solo));
                    pad.loop.classList.toggle('is-active', !!sampler.looping);
                    pad.loop.setAttribute('aria-pressed', String(!!sampler.looping));
                    pad.loop.disabled = !meta.canPlay;
                    pad.reverse.disabled = !meta.canPlay;
                    pad.normalize.disabled = !meta.canPlay;
                    for (const input of pad.parameters) {
                        if (document.activeElement === input) continue;
                        const parameter = input.dataset.samplerParam;
                        const value = parameter === 'volume' ? sampler.volume : parameter === 'pan' ? sampler.pan : sampler.speed;
                        input.value = value;
                        input._samplerLastSent = input.value;
                        const output = pad.root.querySelector(`#samp_${parameter === 'volume' ? 'vol' : parameter === 'pan' ? 'pan' : 'spd'}_${id}`);
                        if (output) output.textContent = parameter === 'pan' ? String(sampler.pan) : Number(value).toFixed(2);
                    }
                    drawWaveform(id, sampler);
                    const fx = pad.fx || {};
                    if (fx.full) syncSamplerFullPresetSelect(fx.full);
                    if (fx.preset) syncSamplerChainPresetSelect(fx.preset);
                    if (fx.chain && document.activeElement !== fx.chain)
                        fx.chain.value = String(sampler.signalChain ?? sampler.chain?.order ?? '');
                    if (fx.mixin) {
                        const mix = `mixin time: ${document.getElementById('fxMixTimeSel')?.value || '2s'}`;
                        if (fx.mixin.textContent !== mix) fx.mixin.textContent = mix;
                    }
                    renderSamplerFxLinks(id, pad.root, sampler);
                    renderSamplerFx(id);
                });
            };
            return { ...commands, refresh };
        }
        // Native tracker transport. The preserved tracker module keeps its
        // grid, editing, copy/clear and .trk dialogs; native owns row deadlines
        // and state. Loop columns 0..19 are supported; drone and sampler columns
        // remain unported.
        // TRACKER_UI_BEGIN
        function createTrackerUi(env) {
            const { rpc, notify, document, window, getSnapshot } = env;
            if (!rpc || !document) return null;
            const currentSnapshot = typeof getSnapshot === 'function' ? getSnapshot : () => null;
            const tracker = {
                isPlaying: false, mode: 'song', currentPatternIdx: 0, currentRow: 0,
                playlist: [0], playlistIndex: 0, patterns: [{ rows: 16, data: {} }],
            };
            const columns = 20, maxRows = 512, maxPatterns = 64;
            const metrics = { cellW: 32, cellH: 16, headerH: 20, rowHeaderW: 30 };
            let nativeKey = '', pendingWrites = 0, applyingSong = false, reloadPending = false;
            let activeSongApply = null;
            let syncing = false, syncDirty = false, syncWaiters = [], syncEpoch = 0, activeSync = null;
            let loadingSong = false;
            let lastHighlightedRow = -1, highlightedPatternIdx = -1;
            let playRequest = 0, pausePending = Promise.resolve();
            const playButton = document.getElementById('trackerPlayBtn');
            const stopButton = document.getElementById('trackerStopBtn');
            const transportButtons = [...document.querySelectorAll('.tracker-transport-actions button')];
            const extraTransport = transportButtons.filter(button => button !== playButton && button !== stopButton);
            const saveSongButton = extraTransport[0], loadSongButton = extraTransport[1];
            const loadSongFile = document.getElementById('loadSongFile');
            const patternButtons = [...document.querySelectorAll('.tracker-pattern-actions button')];
            const addPatternButton = patternButtons[0], clonePatternButton = patternButtons[1], deletePatternButton = patternButtons[2];
            const songModeButton = document.getElementById('trackerSongModeBtn');
            const patternModeButton = document.getElementById('trackerPatternModeBtn');
            const patternSelect = document.getElementById('patternSelect');
            const sequenceInput = document.getElementById('trackerSequenceInput');
            const addRowButton = document.getElementById('trackerAddRowBtn');
            const followToggle = document.getElementById('trackerFollow');
            const runState = document.getElementById('trackerRunState');
            const modeState = document.getElementById('trackerModeState');
            const patternInfo = document.getElementById('trackerPatternInfo');
            const canvas = document.getElementById('trackerCanvas');
            const ctx = canvas && typeof canvas.getContext === 'function'
                ? canvas.getContext('2d', { alpha: false }) : null;
            const activate = element => {
                if (!element) return;
                element.disabled = false;
                if (typeof element.removeAttribute === 'function') element.removeAttribute('title');
            };
            [playButton, stopButton, saveSongButton, loadSongButton, loadSongFile,
                addPatternButton, clonePatternButton, deletePatternButton, songModeButton,
                patternModeButton, patternSelect, sequenceInput, addRowButton, followToggle].forEach(activate);
            const listen = (element, type, handler) => {
                if (element && typeof element.addEventListener === 'function') element.addEventListener(type, handler);
            };
            const getPatternIndex = value => {
                const index = Number(value);
                return Number.isInteger(index) && index >= 0 && index < tracker.patterns.length ? index : 0;
            };
            const currentPattern = () => tracker.patterns[getPatternIndex(tracker.currentPatternIdx)];
            const statusKey = status => [status?.epoch, status?.revision, status?.patternCount,
                status?.playlistLength, status?.selectedPattern, status?.mode].join(':');
            const send = async request => {
                ++pendingWrites;
                try {
                    const reply = await rpc({ operation: 'tracker', ...request });
                    if (reply?.ok) {
                        if (reply.tracker) nativeKey = statusKey(reply.tracker);
                    } else if (reply?.error) notify(reply.error);
                    return reply;
                } catch (error) {
                    notify(error?.message ?? String(error));
                    return null;
                } finally { --pendingWrites; }
            };
            // Compact rows*20 payload stays inside the 32 KiB bridge envelope even
            // for a fully populated 512-row pattern.
            const patternPayload = pattern => {
                const rows = Number(pattern?.rows) || 16;
                const codes = { ON: 'N', OFF: 'F', MUT: 'M', UNM: 'U', LOP: 'L' };
                let data = '';
                for (let row = 0; row < rows; ++row)
                    for (let column = 0; column < columns; ++column)
                        data += codes[pattern?.data?.[`${row}_${column}`]] || '.';
                return { rows, data };
            };
            const renderSequence = () => {
                if (sequenceInput) sequenceInput.value = tracker.playlist
                    .map(value => String(value || 0).padStart(2, '0')).join(', ');
            };
            const updatePatternSelect = () => {
                if (!patternSelect) return;
                if (typeof patternSelect.replaceChildren === 'function') patternSelect.replaceChildren();
                else patternSelect.innerHTML = '';
                for (let index = 0; index < tracker.patterns.length; ++index) {
                    const option = document.createElement('option');
                    option.value = String(index);
                    option.textContent = String(index).padStart(2, '0');
                    patternSelect.appendChild(option);
                }
                patternSelect.value = String(getPatternIndex(tracker.currentPatternIdx));
            };
            const updateControlUI = () => {
                const mode = tracker.mode === 'pattern' ? 'pattern' : 'song';
                const modeLabel = mode.toUpperCase();
                const isPlaying = tracker.isPlaying;
                const patternIndex = getPatternIndex(tracker.currentPatternIdx);
                const rowCount = Math.max(1, Number(tracker.patterns[patternIndex]?.rows) || 16);
                if (playButton) {
                    playButton.textContent = isPlaying ? `STOP ${modeLabel}` : `[P]LAY ${modeLabel}`;
                    playButton.setAttribute('aria-pressed', String(isPlaying));
                    playButton.classList.toggle('is-running', isPlaying);
                }
                if (runState) {
                    runState.dataset.state = isPlaying ? 'running' : 'stopped';
                    const label = typeof runState.querySelector === 'function' ? runState.querySelector('strong') : null;
                    if (label) label.textContent = isPlaying ? `RUNNING ${modeLabel}` : 'STOPPED';
                }
                if (modeState) modeState.textContent = `${modeLabel} MODE`;
                if (songModeButton) songModeButton.setAttribute('aria-pressed', String(mode === 'song'));
                if (patternModeButton) patternModeButton.setAttribute('aria-pressed', String(mode === 'pattern'));
                if (patternInfo) patternInfo.textContent = `PAT ${String(patternIndex).padStart(2, '0')} · ${rowCount} ROWS`;
                if (addRowButton) addRowButton.disabled = rowCount >= maxRows;
            };
            const draw = () => {
                if (!canvas || !ctx) return;
                const pattern = currentPattern();
                const rowCount = Math.max(1, Number(pattern?.rows) || 16);
                const totalColumns = columns;
                const width = metrics.rowHeaderW + totalColumns * metrics.cellW;
                const height = metrics.headerH + rowCount * metrics.cellH;
                const dpr = (window && Number(window.devicePixelRatio)) || 1;
                if (canvas.width !== width * dpr || canvas.height !== height * dpr) {
                    canvas.width = width * dpr; canvas.height = height * dpr;
                    if (canvas.style) { canvas.style.width = width + 'px'; canvas.style.height = height + 'px'; }
                }
                if (typeof ctx.resetTransform === 'function') ctx.resetTransform();
                else if (typeof ctx.setTransform === 'function') ctx.setTransform(1, 0, 0, 1, 0, 0);
                ctx.scale(dpr, dpr);
                ctx.fillStyle = '#000'; ctx.fillRect(0, 0, width, height);
                ctx.fillStyle = '#444'; ctx.fillRect(0, 0, width, metrics.headerH);
                ctx.fillStyle = '#fff'; ctx.font = '9px "Courier New", monospace'; ctx.textAlign = 'center';
                for (let column = 0; column < totalColumns; ++column)
                    ctx.fillText(String(column + 1), metrics.rowHeaderW + column * metrics.cellW + metrics.cellW / 2, 13);
                for (let row = 0; row < rowCount; ++row) {
                    const y = metrics.headerH + row * metrics.cellH;
                    const active = tracker.isPlaying && row === lastHighlightedRow
                        && tracker.currentPatternIdx === highlightedPatternIdx;
                    if (active) { ctx.fillStyle = '#222'; ctx.fillRect(0, y, width, metrics.cellH); }
                    ctx.fillStyle = active ? '#0f0' : '#666';
                    ctx.fillText(String(row), metrics.rowHeaderW / 2, y + 11);
                    ctx.strokeStyle = '#222'; ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(width, y); ctx.stroke();
                    for (let column = 0; column < totalColumns; ++column) {
                        const key = `${row}_${column}`;
                        const value = pattern?.data?.[key] || '---';
                        const x = metrics.rowHeaderW + column * metrics.cellW;
                        if (value === 'ON') ctx.fillStyle = '#0f0';
                        else if (value === 'OFF') ctx.fillStyle = '#f00';
                        else if (value !== '---') ctx.fillStyle = '#ff0';
                        else ctx.fillStyle = '#444';
                        ctx.fillText(value, x + metrics.cellW / 2, y + 11);
                        if (row === 0) {
                            ctx.strokeStyle = '#222'; ctx.beginPath();
                            ctx.moveTo(x, 0); ctx.lineTo(x, height); ctx.stroke();
                        }
                    }
                }
            };
            const renderGrid = () => { draw(); };
            const highlightRow = row => {
                lastHighlightedRow = row;
                highlightedPatternIdx = getPatternIndex(tracker.currentPatternIdx);
                renderGrid();
            };
            const pruneCells = data => {
                const result = {};
                for (const [key, value] of Object.entries(data || {})) {
                    const match = /^(0|[1-9]\d*)_(0|[1-9]\d*)$/.exec(key);
                    if (!match) continue;
                    if (Number(match[2]) >= columns || typeof value !== 'string') continue;
                    if (!['ON', 'OFF', 'MUT', 'UNM', 'LOP'].includes(value)) continue;
                    result[key] = value;
                }
                return result;
            };
            const applySongReply = reply => {
                if (!reply?.ok || !reply.song) return false;
                const patterns = Array.isArray(reply.song.patterns) && reply.song.patterns.length
                    ? reply.song.patterns.map(pattern => ({
                        rows: Math.max(1, Math.min(maxRows, Number(pattern?.rows) || 16)),
                        data: pruneCells(pattern?.data),
                    })) : [{ rows: 16, data: {} }];
                tracker.patterns = patterns;
                const playlist = Array.isArray(reply.song.playlist)
                    ? reply.song.playlist.map(Number).filter(index => Number.isInteger(index) && index >= 0 && index < patterns.length)
                    : [];
                tracker.playlist = playlist.length ? playlist : [0];
                tracker.mode = reply.tracker?.mode === 'pattern' ? 'pattern' : 'song';
                tracker.currentPatternIdx = getPatternIndex(reply.tracker?.selectedPattern);
                tracker.currentRow = Number(reply.tracker?.row) || 0;
                tracker.playlistIndex = Number(reply.tracker?.playlistIndex) || 0;
                tracker.isPlaying = !!reply.tracker?.playing;
                nativeKey = statusKey(reply.tracker);
                reloadPending = false;
                updateControlUI(); updatePatternSelect(); renderSequence(); renderGrid();
                return true;
            };
            const applySong = () => {
                if (loadingSong) return Promise.resolve(false);
                if (applyingSong) return activeSongApply || Promise.resolve(false);
                applyingSong = true;
                const run = (async () => {
                    try {
                        if (applySongReply(await send({ action: 'get' }))) return true;
                        // Failed/malformed status fetches are retried once before the
                        // poll loop's next attempt; nativeKey advances only on a valid song.
                        if (applySongReply(await send({ action: 'get' }))) return true;
                        reloadPending = true;
                        return false;
                    } catch (error) {
                        reloadPending = true;
                        return false;
                    } finally {
                        applyingSong = false;
                        if (activeSongApply === run) activeSongApply = null;
                    }
                })();
                activeSongApply = run;
                return run;
            };
            const fetchStatus = async epoch => {
                if (epoch !== syncEpoch) return { cancelled: true };
                let status = await send({ action: 'status' });
                if (epoch !== syncEpoch) return { cancelled: true };
                if (!status?.ok) {
                    // Retry one transient status-fetch failure before reloading.
                    status = await send({ action: 'status' });
                    if (epoch !== syncEpoch) return { cancelled: true };
                }
                return { status };
            };
            const syncAllOnce = async epoch => {
                if (epoch !== syncEpoch) return 'cancelled';
                const patterns = Array.isArray(tracker.patterns) && tracker.patterns.length
                    ? tracker.patterns : [{ rows: 16, data: {} }];
                if (patterns.length > maxPatterns) {
                    notify(`At most ${maxPatterns} tracker patterns are supported`);
                    return 'failed';
                }
                for (let index = 0; index < patterns.length; ++index) {
                    if (epoch !== syncEpoch) return 'cancelled';
                    const reply = await send({ action: 'setPattern', index,
                        ...patternPayload(patterns[index]) });
                    if (epoch !== syncEpoch) return 'cancelled';
                    if (!reply?.ok) return 'failed';
                }
                const firstStatus = await fetchStatus(epoch);
                if (firstStatus.cancelled) return 'cancelled';
                let status = firstStatus.status;
                if (!status?.ok) return 'failed';
                let count = Number(status?.tracker?.patternCount) || 0;
                while (count > patterns.length) {
                    if (epoch !== syncEpoch) return 'cancelled';
                    const reply = await send({ action: 'deletePattern', index: patterns.length });
                    if (epoch !== syncEpoch) return 'cancelled';
                    if (!reply?.ok) return 'failed';
                    const nextStatus = await fetchStatus(epoch);
                    if (nextStatus.cancelled) return 'cancelled';
                    status = nextStatus.status;
                    if (!status?.ok) return 'failed';
                    count = Number(status?.tracker?.patternCount) || 0;
                }
                if (epoch !== syncEpoch) return 'cancelled';
                if (!(await send({ action: 'setPlaylist',
                    playlist: Array.isArray(tracker.playlist) && tracker.playlist.length ? tracker.playlist : [0] }))?.ok)
                    return epoch === syncEpoch ? 'failed' : 'cancelled';
                if (epoch !== syncEpoch) return 'cancelled';
                if (!(await send({ action: 'setMode', mode: tracker.mode === 'pattern' ? 'pattern' : 'song' }))?.ok)
                    return epoch === syncEpoch ? 'failed' : 'cancelled';
                if (epoch !== syncEpoch) return 'cancelled';
                if (!(await send({ action: 'selectPattern', index: getPatternIndex(tracker.currentPatternIdx) }))?.ok)
                    return epoch === syncEpoch ? 'failed' : 'cancelled';
                return 'ok';
            };
            // Structural edits are serialized and coalesced so rapid add/clone/
            // delete cannot interleave; a .trk load fences this epoch first.
            const syncAll = () => new Promise(resolve => {
                if (loadingSong) { resolve(false); return; }
                const epoch = syncEpoch;
                syncWaiters.push(resolve);
                if (syncing) { syncDirty = true; return; }
                syncing = true; syncDirty = false;
                let finishSync = null;
                activeSync = new Promise(done => { finishSync = done; });
                (async () => {
                    let ok = true, cancelled = false;
                    try {
                        do {
                            syncDirty = false;
                            const result = await syncAllOnce(epoch);
                            if (result === 'cancelled' || epoch !== syncEpoch) { ok = false; cancelled = true; break; }
                            if (result !== 'ok') { ok = false; break; }
                        } while (syncDirty && epoch === syncEpoch);
                        if (!ok && !cancelled && epoch === syncEpoch) await applySong();
                    } catch (error) {
                        ok = false;
                        notify(error?.message ?? String(error));
                        if (epoch === syncEpoch) await applySong();
                    }
                    syncing = false;
                    const waiters = syncWaiters; syncWaiters = [];
                    for (const done of waiters) { try { done(ok); } catch (error) { /* UI */ } }
                    if (finishSync) finishSync();
                    activeSync = null;
                })();
            });
            // Serialize/fence any in-flight structural sync before a .trk load.
            // The epoch bump stops pending syncAllOnce steps from touching the
            // loaded song; waiting drains any already-dispatched request first.
            const fenceSyncForLoad = async () => {
                ++syncEpoch;
                syncDirty = false;
                if (activeSync) await activeSync;
                if (activeSongApply) await activeSongApply;
            };
            const applyStatus = status => {
                if (!status) return;
                const key = statusKey(status);
                if (!pendingWrites && !applyingSong && !syncing && !loadingSong
                    && (reloadPending || key !== nativeKey) && !status.playing) {
                    applySong();
                }
                const playing = !!status.playing;
                const row = Math.max(0, Number(status.row) || 0);
                const pattern = Math.max(0, Number(status.pattern) || 0);
                const playlistIndex = Math.max(0, Number(status.playlistIndex) || 0);
                const follow = followToggle?.checked;
                const showPattern = playing && (status.mode === 'pattern' || follow);
                const highlight = playing ? row : -1;
                const changed = tracker.isPlaying !== playing || tracker.currentRow !== row
                    || tracker.playlistIndex !== playlistIndex
                    || lastHighlightedRow !== highlight
                    || highlightedPatternIdx !== pattern
                    || (showPattern && tracker.currentPatternIdx !== pattern);
                tracker.isPlaying = playing;
                tracker.currentRow = row;
                tracker.playlistIndex = playlistIndex;
                if (showPattern) tracker.currentPatternIdx = pattern;
                lastHighlightedRow = highlight;
                highlightedPatternIdx = pattern;
                if (changed) { updateControlUI(); renderGrid(); }
            };
            const togglePlay = async () => {
                if (tracker.isPlaying) {
                    // Reference pause keeps the row/playlist cursor and loop audio.
                    ++playRequest;
                    const pending = send({ action: 'pause' });
                    pausePending = pending.then(() => undefined, () => undefined);
                    tracker.isPlaying = false;
                    updateControlUI(); renderGrid();
                    return;
                }
                if (!currentSnapshot()?.audioReady) { notify('Audio is not ready'); return; }
                const request = ++playRequest;
                if (!(await syncAll())) return;
                await pausePending;
                if (request !== playRequest) return;
                // Omit row/playlistIndex: the native owner resumes its retained
                // cursor deterministically even across a rapid pause/play toggle.
                const reply = await send({ action: 'play',
                    mode: tracker.mode === 'pattern' ? 'pattern' : 'song',
                    pattern: getPatternIndex(tracker.currentPatternIdx) });
                if (request !== playRequest) return;
                if (reply?.ok) { tracker.isPlaying = true; updateControlUI(); renderGrid(); }
            };
            const stop = () => {
                ++playRequest;
                send({ action: 'stop' });
                const current = currentSnapshot();
                if (current?.audioReady) {
                    rpc({ operation: 'loop', action: 'stopAll', track: 0, value: 0,
                        generation: current.generation, expiresAt: Date.now() + 3000 }).catch(() => {});
                    rpc({ operation: 'drone', action: 'stopAll', id: 0 }).catch(() => {});
                }
                tracker.isPlaying = false;
                tracker.currentRow = 0;
                tracker.playlistIndex = 0;
                lastHighlightedRow = -1;
                updateControlUI(); renderGrid();
            };
            const cellClick = async (row, column) => {
                const pattern = currentPattern();
                if (!pattern || !Number.isInteger(row) || !Number.isInteger(column)
                    || row < 0 || column < 0 || column >= columns
                    || row >= Math.max(1, Number(pattern.rows) || 16)) return;
                if (!pattern.data || typeof pattern.data !== 'object') pattern.data = {};
                const key = `${row}_${column}`;
                const patternIndex = getPatternIndex(tracker.currentPatternIdx);
                const hadPrevious = Object.prototype.hasOwnProperty.call(pattern.data, key);
                const previous = hadPrevious ? pattern.data[key] : undefined;
                const cycles = ['---', 'ON', 'OFF', 'MUT', 'UNM', 'LOP'];
                let index = cycles.indexOf(pattern.data[key] || '---');
                if (index < 0) index = 0;
                const next = cycles[(index + 1) % cycles.length];
                if (next === '---') delete pattern.data[key];
                else pattern.data[key] = next;
                renderGrid();
                const reply = await send({ action: 'setCell', pattern: patternIndex,
                    row, column, command: next });
                if (!reply?.ok) {
                    const current = Object.prototype.hasOwnProperty.call(pattern.data, key)
                        ? pattern.data[key] : '---';
                    if (current === next) {
                        if (hadPrevious) pattern.data[key] = previous;
                        else delete pattern.data[key];
                        renderGrid();
                    }
                }
            };
            const appendPattern = pattern => {
                if (tracker.patterns.length >= maxPatterns) {
                    notify(`At most ${maxPatterns} tracker patterns are supported`);
                    return;
                }
                tracker.patterns.push(pattern);
                tracker.currentPatternIdx = tracker.patterns.length - 1;
                updatePatternSelect(); updateControlUI(); renderGrid();
                syncAll();
            };
            const selectPattern = async index => {
                const previous = tracker.currentPatternIdx;
                const next = getPatternIndex(index);
                tracker.currentPatternIdx = next;
                if (patternSelect) patternSelect.value = String(next);
                updateControlUI(); renderGrid();
                const reply = await send({ action: 'selectPattern', index: next });
                if (!reply?.ok && tracker.currentPatternIdx === next) {
                    tracker.currentPatternIdx = previous;
                    if (patternSelect) patternSelect.value = String(getPatternIndex(previous));
                    updateControlUI(); renderGrid();
                }
            };
            const setMode = async mode => {
                const previous = tracker.mode;
                tracker.mode = mode === 'pattern' ? 'pattern' : 'song';
                updateControlUI();
                const reply = await send({ action: 'setMode', mode: tracker.mode });
                if (!reply?.ok && tracker.mode === (mode === 'pattern' ? 'pattern' : 'song')) {
                    tracker.mode = previous;
                    updateControlUI();
                }
            };
            const updateSequence = async value => {
                const previousPlaylist = tracker.playlist.slice();
                const previousIndex = tracker.playlistIndex;
                const numbers = (String(value).match(/\d+/g) || [])
                    .map(Number)
                    .filter(index => Number.isInteger(index) && index >= 0 && index < tracker.patterns.length);
                tracker.playlist = numbers.length ? numbers : [0];
                tracker.playlistIndex %= tracker.playlist.length;
                renderSequence();
                const sentPlaylist = tracker.playlist.slice();
                const reply = await send({ action: 'setPlaylist', playlist: sentPlaylist });
                if (!reply?.ok && tracker.playlist.length === sentPlaylist.length
                    && tracker.playlist.every((entry, i) => entry === sentPlaylist[i])) {
                    tracker.playlist = previousPlaylist;
                    tracker.playlistIndex = previousIndex;
                    renderSequence();
                }
            };
            const normalizePlaylist = values => {
                const playlist = (Array.isArray(values) ? values : [])
                    .map(value => Number(value))
                    .filter(index => Number.isInteger(index) && index >= 0 && index < tracker.patterns.length);
                return playlist.length ? playlist : [0];
            };
            const loadSong = async event => {
                const file = event?.target?.files?.[0];
                if (!file) return;
                try {
                    const text = await file.text();
                    const data = JSON.parse(text);
                    if (!data || typeof data !== 'object' || Array.isArray(data))
                        throw new Error('Invalid song file');
                    ++playRequest;
                    loadingSong = true;
                    try {
                        // One validated native import: stop playback, reset/select
                        // pattern zero, prune unsupported columns and publish once.
                        // Fence/serialize in-flight structural sync first so stale
                        // pattern/playlist/mode writes cannot overwrite it.
                        await fenceSyncForLoad();
                        const reply = await send({ action: 'load', song: data });
                        if (!reply?.ok) return;
                        if (applySongReply(reply)) {
                            if (window && typeof window.alert === 'function') window.alert('Song loaded!');
                        } else {
                            reloadPending = true;
                        }
                    } finally {
                        loadingSong = false;
                    }
                } catch (error) {
                    notify(error?.message ?? 'Invalid song file');
                } finally {
                    try { event.target.value = ''; } catch (error) { /* file input */ }
                }
            };
            const saveSong = () => {
                if (!window || typeof window.Blob !== 'function' || !window.URL) {
                    notify('Song export is unavailable');
                    return;
                }
                const snapshot = currentSnapshot();
                const data = {
                    version: 'v0.76.16', type: 'ascii_tracker_song',
                    playlist: tracker.playlist.slice(),
                    patterns: tracker.patterns.map(pattern => ({
                        rows: Number(pattern.rows) || 16, data: { ...(pattern.data || {}) },
                    })),
                    loopColumns: columns, droneColumns: 0,
                    bpm: Number(snapshot?.syncBpm) || 120,
                    timeSig: { num: Number(snapshot?.syncNum) || 4, den: Number(snapshot?.syncDen) || 4 },
                };
                const blob = new window.Blob([JSON.stringify(data, null, 2)], { type: 'application/json' });
                const url = window.URL.createObjectURL(blob);
                const link = document.createElement('a');
                link.href = url; link.download = `song_${Date.now()}.trk`; link.click();
                if (typeof window.setTimeout === 'function')
                    window.setTimeout(() => window.URL.revokeObjectURL(url), 100);
            };
            listen(playButton, 'click', () => { togglePlay(); });
            listen(stopButton, 'click', () => { stop(); });
            listen(saveSongButton, 'click', () => { saveSong(); });
            listen(loadSongButton, 'click', () => { if (loadSongFile && loadSongFile.click) loadSongFile.click(); });
            listen(loadSongFile, 'change', event => { loadSong(event); });
            listen(addPatternButton, 'click', () => {
                appendPattern({ rows: 16, data: {} });
            });
            listen(clonePatternButton, 'click', () => {
                const source = currentPattern();
                if (!source) return;
                appendPattern({ rows: Math.max(1, Number(source.rows) || 16),
                    data: { ...(source.data || {}) } });
            });
            listen(deletePatternButton, 'click', () => {
                if (tracker.patterns.length <= 1) return;
                const deleted = getPatternIndex(tracker.currentPatternIdx);
                tracker.patterns.splice(deleted, 1);
                const replacement = Math.min(deleted, tracker.patterns.length - 1);
                tracker.playlist = tracker.playlist.map(index => {
                    if (index < deleted) return index;
                    if (index > deleted) return index - 1;
                    return replacement;
                });
                tracker.playlist = normalizePlaylist(tracker.playlist);
                tracker.playlistIndex %= tracker.playlist.length;
                tracker.currentPatternIdx = replacement;
                updatePatternSelect(); renderSequence(); updateControlUI(); renderGrid();
                syncAll();
            });
            listen(songModeButton, 'click', () => { setMode('song'); });
            listen(patternModeButton, 'click', () => { setMode('pattern'); });
            listen(patternSelect, 'change', () => { selectPattern(patternSelect.value); });
            listen(sequenceInput, 'input', () => {
                if (sequenceInput) sequenceInput.value = String(sequenceInput.value || '').replace(/[^0-9, ]/g, '');
            });
            listen(sequenceInput, 'change', () => { updateSequence(sequenceInput.value); });
            listen(addRowButton, 'click', async () => {
                const pattern = currentPattern();
                if (!pattern || Number(pattern.rows) >= maxRows) return;
                const patternIndex = getPatternIndex(tracker.currentPatternIdx);
                const previousRows = Number(pattern.rows) || 0;
                pattern.rows = previousRows + 1;
                updateControlUI(); renderGrid();
                const reply = await send({ action: 'setPattern', index: patternIndex,
                    ...patternPayload(pattern) });
                if (!reply?.ok && Number(pattern.rows) === previousRows + 1) {
                    pattern.rows = previousRows;
                    updateControlUI(); renderGrid();
                }
            });
            listen(canvas, 'click', event => {
                if (!canvas) return;
                const rect = canvas.getBoundingClientRect();
                const x = event.clientX - rect.left, y = event.clientY - rect.top;
                if (y < metrics.headerH || x < metrics.rowHeaderW) return;
                const row = Math.floor((y - metrics.headerH) / metrics.cellH);
                const column = Math.floor((x - metrics.rowHeaderW) / metrics.cellW);
                cellClick(row, column);
            });
            updatePatternSelect(); renderSequence(); updateControlUI(); renderGrid();
            applySong();
            return { applyStatus };
        }
        // TRACKER_UI_END
        const trackerNative = createTrackerUi({
            rpc, notify, document, window,
            getSnapshot: () => snapshot
        });
        async function poll() {
            try {
                const snapshotFence=inputFxMutationSerial;
                const reply=await rpc({operation:'snapshot',knownGeneration:snapshot?.generation??0,knownWaveforms:rows.map(r=>r.waveformId??0)});if(!reply.ok)throw Error(reply.error || 'State unavailable');
                if(!alive)return;
                if(snapshot && reply.generation!==snapshot.generation){scheduler.reset();stutter.cancel();keyboard.cancel();releaseCapturedPointers();rows.forEach(r=>{r.waveformId=0;r.wavePeaks=null;});}
                if(reply.frame!==lastFrame || reply.generation!==snapshot?.generation){lastFrame=reply.frame;advancedAt=Date.now();}
                snapshot=reply;inputFxSnapshotSerial=snapshotFence;
                if(typeof trackerNative!=='undefined')trackerNative?.applyStatus(reply.tracker);
                midi.render(reply.midi);
                mergeNotice.observe(reply);
                // Native navigation owns export cancellation; late frontend cleanup could cancel a new picker.
                if(!rows.length){releaseStutter(20);createRows(reply);createLiveRows(reply);}
                if(pending) {
                    if(reply.generation!==pending.generation){pending.reject(Error('Audio configuration changed'));pending=null;}
                    else if(pending.delayTrack!==undefined){
                        const t=reply.tracks[pending.delayTrack];
                        if(t.delayRequestId!==pending.id){pending.reject(Error('Delay outcome was superseded; check state before retrying'));pending=null;}
                        else if(!t.delayPending){t.delayReady?pending.resolve():pending.reject(Error('Delay edit failed, was busy or cancelled'));pending=null;}
                        else if(Date.now()>pending.deadline)error='Delay is still preparing; check state before retrying.';
                    }
                    else if(pending.duskTrack!==undefined){
                        const t=reply.tracks[pending.duskTrack];
                        if(t.duskRequestId!==pending.id){pending.reject(Error('Dusk outcome was superseded; inspect state before retrying'));pending=null;}
                        else if(!t.duskPending){t.duskReady?pending.resolve():pending.reject(Error('Dusk edit failed or was cancelled'));pending=null;}
                        else if(Date.now()>pending.deadline)error='Dusk is waiting for audio; inspect state before retrying.';
                    }
                    else if(pending.grizTrack!==undefined){
                        const t=reply.tracks[pending.grizTrack];
                        if(t.grizRequestId!==pending.id){pending.reject(Error('griz outcome was superseded; inspect state before retrying'));pending=null;}
                        else if(!t.grizPending){t.grizReady?pending.resolve():pending.reject(Error('griz edit failed or was cancelled'));pending=null;}
                        else if(Date.now()>pending.deadline)error='griz is waiting for audio; inspect state before retrying.';
                    }
                    else if(pending.zigZTrack!==undefined){
                        const t=reply.tracks[pending.zigZTrack];
                        if(t.zigZRequestId!==pending.id){pending.reject(Error('zigZ outcome was superseded; inspect state before retrying'));pending=null;}
                        else if(!t.zigZPending){t.zigZReady?pending.resolve():pending.reject(Error('zigZ edit failed or was cancelled'));pending=null;}
                        else if(Date.now()>pending.deadline)error='zigZ is waiting for audio; inspect state before retrying.';
                    }
                    else if(pending.reverbTrack!==undefined){
                        const t=reply.tracks[pending.reverbTrack];
                        if(t.reverbRequestId!==pending.id){pending.reject(Error('Reverb outcome was superseded; check state before retrying'));pending=null;}
                        else if(!t.reverbPending){t.reverbReady?pending.resolve():pending.reject(Error('Reverb edit failed, was busy or cancelled'));pending=null;}
                        else if(Date.now()>pending.deadline)error='Reverb is still preparing; check state before retrying.';
                    }
                    else if(pending.arpTrack!==undefined){
                        const t=reply.tracks[pending.arpTrack];
                        if(t.arpRequestId!==pending.id){pending.reject(Error('Arp outcome was superseded; check state before retrying'));pending=null;}
                        else if(!t.arpPending){t.arpReady?pending.resolve():pending.reject(Error('Arp edit failed or was cancelled'));pending=null;}
                        else if(Date.now()>pending.deadline)error='Arp is still preparing; check state before retrying.';
                    }
                    else if(reply.lastRequestId===pending.id){reply.rejected?pending.reject(Error('Action is unavailable in the current loop state')):pending.resolve();pending=null;}
                    else if(reply.lastRequestId>pending.id){pending.reject(Error('Action outcome was superseded by another controller; check loop state before retrying'));pending=null;}
                    else if(Date.now()>pending.deadline){error='Audio is paused; the action remains queued until processing resumes.';}
                }
                refresh();scheduler.pump();
            } catch(e) {if(alive)notify(e.message);}
            finally {if(alive)pollTimer=setTimeout(poll,snapshot?.tracks.some(t=>t.state==='recording'&&t.dynamicRecorded)?16:66);}
        }
        window.addEventListener('pagehide',()=>{stutter.cancel();releaseStutter(20);alive=false;scheduler.close();keyboard.cancel();releaseCapturedPointers();stickyObserver.disconnect();clearTimeout(pollTimer);if(pending)pending.reject(Error('Editor closed'));pending=null;});
        document.title='Aion-Looper';
        poll();
    });
})();
