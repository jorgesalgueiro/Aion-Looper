// Markup methods and effect colours copied from the preserved GPL-2.0 reference.
// See resources/ui/LICENSE. Only presentation code executes in this adapter.
(() => {
    const state = {loops: [], samplers: [], customEffects: {}, fxPresets: {}, globalPresets: {}, soloState: {active: false}, globalOverdubMode: false, globalSubstituteMode: false, keyMapping: {kbd: {}}};
    const SamplerManager = {escapeHTML: value => String(value).replace(/[&<>"']/g, ch => ({'&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;', "'":'&#39;'}[ch]))};
    // Presentation-only projection of native drones for the copied original
    // LIVE mixer/panel renderers. No browser audio engine or DroneSynth exists.
    const DroneSynth = {instances: [], soloInstanceId: -1};
    const I18n = {t: key => key.replace(/^TIP_/, '').replaceAll('_', ' ')};
const effectColors = {
    reverb: 'lightblue',
    machineReverb: 'cyan',
    delay: 'green',
    distortion: 'yellow',
    fuzz: 'orange',
    overdrive: 'red',
    compressor: 'lightgreen',
    arpDelay: '#e0f',
    dusk: 'SlateBlue',
    harmony: '#F5F5DC',
    griz: 'gray',
    zigZ: '#ff00ff',
    reverse: 'white', 
    eq: '#4fd'
};
    class UIManager {
    static createEffectToggleHTML(loop, index, effectKey, label, prefix = 'loop') {
        const checked = loop.effects[effectKey] ? 'checked' : '';
        const color = effectColors[effectKey] || '#888';
        return `<span style="margin-right: 8px; color: ${color}; white-space:nowrap;">
            <input type="checkbox" ${checked} id="${prefix}-${index}-${effectKey}" 
                   onchange="event.stopPropagation(); state.loops[${index}].toggleEffect('${effectKey}'); EffectManager.setActiveTab(${index});" title="Toggle" aria-label="Toggle ${label}"> 
            <span style="cursor:pointer; text-decoration:underline;" onclick="event.stopPropagation(); EffectManager.goToControl(${index}, '${effectKey}');" title="Go to Controls">${label}</span>
        </span>`;
    }
    static generateEffectsControlsHTML(loop, index, prefix = 'loop') {
        // Just the toggle buttons
        let html = `<div id="${prefix}-fx-container-${index}" style="display:flex; flex-wrap:wrap; gap:5px; margin-top:2px;">`;
        
        const effectMap = {
            'B': { key: 'reverb', label: 'revB' },
            'V': { key: 'machineReverb', label: 'reVm' },
            'D': { key: 'delay', label: 'Dlay' },
            'A': { key: 'arpDelay', label: 'Arpd' },
            'T': { key: 'distortion', label: 'disTr' },
            'F': { key: 'fuzz', label: 'Fuzz' },
            'O': { key: 'overdrive', label: 'Odrv' },
            'C': { key: 'compressor', label: 'Comp' },
            'K': { key: 'dusk', label: 'dusK' },
            'Q': { key: 'eq', label: 'eQ' },
                'Z': { key: 'zigZ', label: 'zigZ' },
                'G': { key: 'griz', label: 'Griz' },
                'H': { key: 'harmony', label: 'Harm' }
            };
            
            // Add reverse effect first (not in signal chain)
            html += UIManager.createEffectToggleHTML(loop, index, 'reverse', 'Rvers', prefix);
        
        // Add other effects in signal chain order
        const uniqueChain = [...new Set((loop.signalChain || "QCATFODBVKZG").split(''))].join('');
        for (const char of uniqueChain) {
            const effect = effectMap[char];
            if (effect) {
                html += UIManager.createEffectToggleHTML(loop, index, effect.key, effect.label, prefix);
            } else {
                // Check custom effects
                for (const [name, fx] of Object.entries(state.customEffects)) {
                    if (fx.code === char) 
                        html += UIManager.createEffectToggleHTML(loop, index, name, fx.name.substring(0,5), prefix);
                }
            }
        }
        html += `</div>`;
        return html;
    }
    static generateLiveLoopHTML(loop, index) {
        let stateColor = '#555'; 
        if (loop.state === 'recording') stateColor = '#f00';
        else if (loop.state === 'armed') stateColor = '#ff0';
        else if (loop.state === 'playing') stateColor = '#0f0';
        else if (loop.state === 'stopped') stateColor = '#0ff';
        else if (loop.state === 'overdubbing') stateColor = '#f0f';
        else if (loop.state === 'substituting') stateColor = '#00cccc';
        else if (loop.state === 'multiplying') stateColor = '#ffaa00';
        else if (loop.state === 'queued') stateColor = '#0088aa';

        return `
        <div class="loop ${loop.state}" id="live-loop-${index}" style="border: 1px solid ${stateColor}; margin-bottom: 5px; height: 120px; box-sizing: border-box; display: flex; flex-direction: column; overflow: hidden;">
            <div class="loop-main-content" style="display: flex; flex-direction: column; gap: 4px; flex: 1; min-width: 0;">
                <div class="loop-header" style="display: flex; justify-content: space-between; align-items: center; cursor: pointer; padding: 8px; min-height: 44px; background: rgba(0,20,20,0.6); border-bottom: 1px dashed ${stateColor};" onclick="LoopManager.handleAction(${index}, 'short')">
                    <div style="display: flex; align-items: center; gap: 8px; overflow: hidden; flex: 1;">
                        <strong style="color: ${stateColor}; pointer-events:none;">[${index + 1}]</strong> 
                        <span style="color: ${stateColor}; font-size: 11px; font-family: 'Courier New', monospace; pointer-events:none;">${(loop.name || `Loop ${index + 1}`).replace(/"/g, '&quot;')}</span>
                    </div>
                    <span class="live-state-text" style="color: ${stateColor}; font-size: 10px; font-weight:bold; pointer-events:none;">${loop.state.toUpperCase()}</span>
                </div>
                <div class="loop-controls" style="padding: 4px; display: flex; justify-content: flex-start; flex-direction: column; min-height: 24px;">
                    ${UIManager.generateEffectsControlsHTML(loop, index, 'live-loop')}
                </div>
            </div>
        </div>
        `;
    }
    static updateLivePerformanceState() {
        const panel = document.getElementById('ws-live');
        if (!panel) return;
        let mode = 'stopped';
        const recStates = ['recording', 'overdubbing', 'substituting', 'multiplying'];
        const anyRec = state.masterRecording || state.loops.some(l => l && recStates.includes(l.state))
            || (window.DroneSynth && DroneSynth.instances && DroneSynth.instances.some(d => d.isRecording));
        const anyArmed = state.loops.some(l => l && (l.state === 'armed' || l.state === 'queued'))
            || state.samplers.some(s => s.state === 'armed');
        const anyPlaying = state.loops.some(l => l && l.state === 'playing')
            || (window.DroneSynth && DroneSynth.instances && DroneSynth.instances.some(d => d.state === 'playing'))
            || state.samplers.some(s => s.state === 'playing' || s.state === 'stopping');
        if (anyRec) mode = 'recording';
        else if (anyArmed) mode = 'armed';
        else if (anyPlaying) mode = 'playing';
        panel.classList.remove('live-recording', 'live-armed', 'live-playing', 'live-stopped');
        panel.classList.add('live-' + mode);
    }
    static getLoopAction(loop) {
        if (state.isFinishingRecording && state.recordingLoopId === loop.id) return 'SAVING';
        if (loop.state === 'playing') {
            if (state.globalSubstituteMode) return 'REPLACE';
            if (state.globalOverdubMode) return 'OVERDUB';
            return 'STOP';
        }
        return {
            empty: 'RECORD', stopped: 'PLAY', armed: 'CANCEL', queued: 'CANCEL',
            recording: 'FINISH', overdubbing: 'FINISH', substituting: 'FINISH',
            multiplying: 'FINISH', stopping: 'STOP NOW'
        }[loop.state];
    }
    static generateLoopHTML(loop, index) {
        const stateSymbols = {
            empty: '( )', armed: '(A)', recording: '(R)',
            playing: '[>]', stopped: '[S]', stopping: '[.]',
            overdubbing: '(O)', substituting: '(-)',
            multiplying: '(M)', queued: '[Q]'
        };
        
        const stateSymbol = stateSymbols[loop.state] || '( )';
        const effectiveDur = loop.duration / loop.playbackRate;
        const durationText = loop.audioBuffer && loop.duration > 0 ? `(${effectiveDur.toFixed(1)}s)` : '';
        const mutedText = loop.muted ? '[MUTED] ' : '';
        const action = this.getLoopAction(loop);
        const isSolo = state.soloState.active && state.soloState.loopId === index;
        const muteStyle = loop.muted ? 'background:#f00; color:#000; border-color:#f00;' : '';
        const soloStyle = isSolo ? 'background:#ff0; color:#000; border-color:#ff0;' : '';
        const volDb = loop.volume <= 0 ? '-inf' : (20 * Math.log10(loop.volume)).toFixed(1);
        const escape = SamplerManager.escapeHTML;
        const presetOptions = Object.keys(state.fxPresets).map(name =>
            `<option value="${escape(name)}" ${state.fxPresets[name] === loop.signalChain ? 'selected' : ''}>[CHAIN] ${escape(name)}</option>`
        ).join('');
        
        const mergeOptions = state.loops.map((l, i) => 
            (i !== index && l.audioBuffer) ? `<option value="${i}">${i+1}</option>` : ''
        ).join('');

        return `
            <div class="loop-main-content">
                <div class="loop-header loop-track-header">
                    <div class="loop-track-identity">
                        <strong>[${index + 1}]</strong>
                        <button type="button" id="loop-action-${index}" class="loop-track-action"
                                onclick="event.stopPropagation(); LoopManager.handleAction(${index}, 'short');"
                                aria-label="Loop ${index + 1}: ${action}" ${action === 'SAVING' ? 'disabled' : ''}>${action}</button>
                        <input type="text" class="track-name" value="${escape(loop.name || '')}" name="loop-name-${index}" placeholder="Loop ${index + 1}"
                               onkeydown="if(event.key==='Enter') this.blur(); event.stopPropagation();"
                               oninput="event.stopPropagation(); state.loops[${index}].name = this.value; if(window.UIManager && UIManager.updateLiveLoop) UIManager.updateLiveLoop(${index});"
                               onclick="event.stopPropagation(); EffectManager.setActiveTab(${index});" aria-label="Loop Name">
                        <div class="track-signal-pair loop-track-signal">
                            <canvas id="loop-wave-${index}" width="180" height="26" title="Click to Export WAV" aria-label="Loop ${index + 1} waveform" onclick="event.stopPropagation(); ProjectManager.exportLoop(${index});"></canvas>
                            <div id="loop-ascii-vu-${index}" class="ascii-vu-meter" aria-label="Loop ${index + 1} output level"></div>
                        </div>
                    </div>
                    <div class="loop-track-summary">
                        <span class="loop-track-state"><span id="loop-state-symbol-${index}">${stateSymbol}</span> <span id="loop-state-text-${index}">${loop.state.toUpperCase()}</span></span>
                        <span id="loop-extra-info-${index}">${mutedText}${durationText}</span>
                    </div>
                </div>
                <div class="loop-controls loop-track-controls">
                    
                    <div class="loop-track-parameters">
                        <div class="loop-track-parameter">
                            <div class="loop-track-parameter-heading"><label for="loop-vol-slider-${index}">Volume</label><span id="loop-vol-display-${index}">${volDb}dB</span></div>
                            <input type="range" id="loop-vol-slider-${index}" min="0" max="2" step="0.01" value="${loop.volume}" title="${I18n.t('TIP_VOL')}"
                                   oninput="UIManager.setLoopVolume(${index}, this.value); EffectManager.setActiveTab(${index});"
                                   onclick="event.stopPropagation()" aria-label="Loop Volume">
                        </div>
                        <div class="loop-track-parameter">
                            <div class="loop-track-parameter-heading"><label for="loop-pan-slider-${index}">Pan</label><span id="loop-pan-display-${index}">${loop.pan}</span></div>
                            <input type="range" id="loop-pan-slider-${index}" min="0" max="10" step="1" value="${loop.pan}" title="${I18n.t('TIP_PAN')}"
                                   oninput="UIManager.setLoopPan(${index}, this.value); EffectManager.setActiveTab(${index});"
                                   onclick="event.stopPropagation()" aria-label="Loop Pan">
                        </div>
                        <div class="loop-track-parameter loop-track-parameter-start">
                            <div class="loop-track-parameter-heading"><label for="loop-start-slider-${index}">Start</label><span id="loop-delay-display-${index}">${Math.floor(loop.startDelay * loop.duration * 1000)}ms</span></div>
                            <input type="range" id="loop-start-slider-${index}" min="0" max="1" step="0.001" value="${loop.startDelay}" title="${I18n.t('TIP_START')}"
                                   oninput="UIManager.setLoopStartDelay(${index}, this.value); EffectManager.setActiveTab(${index});"
                                   onchange="state.loops[${index}].restart(AudioEngine.currentTime + 0.05);"
                                   onclick="event.stopPropagation()" aria-label="Loop Start Delay">
                            <div class="loop-track-mini-actions">
                                <button type="button" class="small" onclick="event.stopPropagation(); UIManager.nudgeLoopStart(${index}, -1)" title="Nudge Left (1/64)" aria-label="Nudge loop start left">&lt;</button>
                                <button type="button" class="small btn-purple" onclick="event.stopPropagation(); UIManager.quantizeLoopStart(${index})" title="Quantize Start to 16th Note">Q</button>
                                <button type="button" class="small" onclick="event.stopPropagation(); UIManager.nudgeLoopStart(${index}, 1)" title="Nudge Right (1/64)" aria-label="Nudge loop start right">&gt;</button>
                            </div>
                        </div>
                        <div class="loop-track-parameter">
                            <div class="loop-track-parameter-heading"><label for="loop-speed-slider-${index}">Speed</label><span id="loop-speed-display-${index}">${loop.playbackRate.toFixed(2)}x</span></div>
                            <input type="range" id="loop-speed-slider-${index}" min="0.25" max="2" step="0.01" value="${loop.playbackRate}" title="${I18n.t('TIP_SPEED')}"
                                   oninput="UIManager.setLoopSpeed(${index}, this.value);"
                                   ondblclick="UIManager.resetLoopSpeed(${index});"
                                   onclick="event.stopPropagation()" aria-label="Loop Playback Speed">
                            <div class="loop-track-mini-actions">
                                <button type="button" class="small btn-cyan" onclick="event.stopPropagation(); state.loops[${index}].toggleHalfSpeed(); EffectManager.setActiveTab(${index});" title="Toggle Half Speed [H]">1/2</button>
                                <button type="button" class="small" onclick="event.stopPropagation(); UIManager.resetLoopSpeed(${index});" title="Reset Loop Playback Speed" ${loop.playbackRate === 1 ? 'disabled' : ''}>1x</button>
                            </div>
                        </div>
                        <div class="loop-track-parameter">
                            <div class="loop-track-parameter-heading"><label for="loop-fbk-slider-${index}">Feedback</label><span id="loop-fbk-display-${index}">${Math.round(loop.feedback * 100)}%</span></div>
                            <input type="range" id="loop-fbk-slider-${index}" min="0" max="1" step="0.01" value="${loop.feedback}" title="Overdub Feedback (Decay); double-click to reset to 80%"
                                   oninput="UIManager.setLoopFeedback(${index}, this.value);"
                                   ondblclick="UIManager.resetLoopFeedback(${index});"
                                   onclick="event.stopPropagation()" aria-label="Loop Overdub Feedback">
                        </div>
                    </div>

                    <div class="loop-track-actions">
                        <div class="loop-track-action-group" role="group" aria-label="Performance controls">
                            <button type="button" class="small" onclick="event.stopPropagation(); LoopManager.toggleMute(${index}); EffectManager.setActiveTab(${index});" style="${muteStyle}" aria-pressed="${loop.muted}" title="${I18n.t('TIP_MUTE')}">${loop.muted ? 'UNM' : 'MUTE'}</button>
                            <button type="button" class="small" onclick="event.stopPropagation(); SoloManager.toggleSolo(${index}); EffectManager.setActiveTab(${index});" style="${soloStyle}" aria-pressed="${isSolo}" title="${I18n.t('TIP_SOLO')}">SOLO</button>
                            <button type="button" class="small" onclick="event.stopPropagation(); state.loops[${index}].retrigger(); EffectManager.setActiveTab(${index});" title="Retrigger [/] — Instantly restart on-beat" ${loop.audioBuffer ? '' : 'disabled'}>RTRG</button>
                            <button type="button" class="small" onclick="event.stopPropagation(); state.loops[${index}].multiply(); EffectManager.setActiveTab(${index});" title="Multiply [\\] — press to capture, press again to extend. No input = double." ${loop.audioBuffer ? '' : 'disabled'}>MULT</button>
                            <button type="button" class="small" onpointerdown="event.preventDefault(); event.stopPropagation(); state.loops[${index}].stutterStart(); const b=this; const up=()=>{state.loops[${index}].stutterStop(); b.classList.remove('btn-active'); window.removeEventListener('pointerup',up); window.removeEventListener('pointercancel',up);}; window.addEventListener('pointerup',up); window.addEventListener('pointercancel',up); b.classList.add('btn-active');" title="Stutter: hold during playback, release to resume" style="touch-action:none; user-select:none;" ${loop.audioBuffer && loop.state === 'playing' ? '' : 'disabled'}>STUT</button>
                        </div>
                        <div class="loop-track-action-group" role="group" aria-label="Audio editing and export">
                            <button type="button" class="small" onclick="event.stopPropagation(); state.loops[${index}].undo(); EffectManager.setActiveTab(${index});" title="Undo Overdub" ${loop.undoStack.length > 0 ? '' : 'disabled'}>UNDO</button>
                            <button type="button" class="small" onclick="event.stopPropagation(); state.loops[${index}].redo(); EffectManager.setActiveTab(${index});" title="Redo Overdub" ${loop.redoStack.length > 0 ? '' : 'disabled'}>REDO</button>
                            <button type="button" class="small" onclick="event.stopPropagation(); state.loops[${index}].normalize(); UIManager.updateLoop(${index}); EffectManager.setActiveTab(${index});" title="${I18n.t('TIP_NORM')}" ${loop.audioBuffer ? '' : 'disabled'}>NORM</button>
                            <button type="button" class="small" onclick="event.stopPropagation(); ProjectManager.exportDryWet('loop', ${index}); EffectManager.setActiveTab(${index});" title="${I18n.t('TIP_SAVE')} Dry/Wet" ${loop.audioBuffer ? '' : 'disabled'}>SAVE</button>
                            <button type="button" class="danger small loop-track-delete" onclick="event.stopPropagation(); state.loops[${index}].clear(); EffectManager.setActiveTab(${index});" title="${I18n.t('TIP_DEL')}">DEL</button>
                        </div>
                    </div>

                    <div class="loop-track-fx-toolbar">
                        <div class="loop-track-fx-group">
                            <button type="button" class="small" onclick="event.stopPropagation(); EffectManager.setActiveTab(${index}); EffectManager.scrollToEffects();" title="Go to FX Controls">FX</button>
                            <select onchange="event.stopPropagation(); EffectManager.applyPresetToLoop(${index}, this.value)"
                                    onclick="event.stopPropagation(); EffectManager.setActiveTab(${index});" title="Load Complete FX-State Preset" aria-label="Load Complete Loop FX Preset">
                                <option value="">FULL PRESET</option>
                                ${Object.keys(state.globalPresets).map(name => `<option value="GLOBAL:${escape(name)}">[FULL] ${escape(name)}</option>`).join('')}
                            </select>
                            <select onchange="event.stopPropagation(); EffectManager.applyPresetToLoop(${index}, this.value)"
                                    onclick="event.stopPropagation(); EffectManager.setActiveTab(${index});" aria-label="Apply FX Preset">
                                <option value="">CHAIN PRESET</option>${presetOptions}
                            </select>
                            <input type="text" value="${escape(loop.signalChain)}"
                                   onchange="event.stopPropagation(); state.loops[${index}].setSignalChain(this.value);"
                                   onclick="event.stopPropagation(); EffectManager.setActiveTab(${index});" title="Manual FX Chain" aria-label="Loop FX Chain">
                            <a href="#mod-sync" onclick="document.getElementById('fxMixTimeSel').focus()" class="mixin-link">mixin time: ${escape(state.fxMixTime || '2s')}</a>
                        </div>
                        <div class="loop-track-fx-group">
                            <label for="merge-src-${index}">MERGE &#8592;</label>
                            <select id="merge-src-${index}" onclick="event.stopPropagation()" aria-label="Merge Source">
                                <option value="">-</option>${mergeOptions}
                            </select>
                            <button type="button" class="small btn-purple" onclick="event.stopPropagation(); LoopManager.mergeLoops(${index}, document.getElementById('merge-src-${index}').value)" title="Merge selected source into this loop">GO</button>
                        </div>
                    </div>

                    ${UIManager.generateEffectsControlsHTML(loop, index)}
                </div>
            </div>
        `;
    }
    }
    const Log={debug(){}};
    class SyncMarkup {
    static renderTimelineMarkers() {
        const markersContainer = document.getElementById('markers');
        if (!markersContainer) return;

        markersContainer.innerHTML = '';

        if (!state.syncEnabled || state.loopLength <= 0) return;

        const timeline = document.getElementById('timeline');
        if (!timeline) return;

        const width = timeline.offsetWidth - 20; // 20 for padding
        const beatsPerBar = state.timeSig.num;
        const totalBeats = beatsPerBar * state.bars;

        // Safety check to prevent infinite loops or UI freezing
        if (!totalBeats || totalBeats <= 0 || totalBeats > 256) {
             Log.debug('Scales', 'Invalid beat count:', totalBeats);
             return;
        }

        for (let beat = 0; beat < totalBeats; beat++) {
            const beatNumber = beat + 1;
            const position = (beat / totalBeats) * width; // Use beat, not beatNumber, for 0-indexed start

            const marker = document.createElement('div');
            marker.className = 'timeline-marker';
            marker.style.left = `${position + 10}px`;

            const label = document.createElement('span');
            label.className = 'timeline-marker-label';

            if (beat % beatsPerBar === 0) {
                // Bar marker
                marker.classList.add('bar');
                const barNumber = Math.floor(beat / beatsPerBar) + 1;
                label.textContent = `Bar ${barNumber}`;
                marker.style.height = '70px'; // Taller bar markers
            } else {
                // Beat marker
                label.textContent = `${beatNumber}`;
            }

            marker.appendChild(label);
            markersContainer.appendChild(marker);
        }
    }
    }
    class MasterMixManager {
    static renderLive(container) {
        if(!container) return;
        let html = `<div class="live-mixer-console">`;
        const sliderStyle = "writing-mode: vertical-lr; direction: rtl; -webkit-appearance: none; appearance: none; background: #222; border: 1px solid #444; width: 32px; height: 120px; margin: 0; cursor: ns-resize; touch-action: none; position: relative; z-index: 1;";
        const stripStyle = "display:flex; flex:0 0 auto; flex-direction:column; align-items:center; gap:4px; min-width:60px; background:#050505; border:1px solid #333; padding:8px 4px;";
        const valStyle = "font-size:9px; color:#888; text-align:center; height:12px; font-family:monospace;";
        const btnMuteStyle = "font-size:8px; padding:2px 4px; height: 20px; margin-bottom: 2px; min-height: unset;";

        html += `<div style="${stripStyle} border-top:2px solid #f00; margin-right: 5px;" onwheel="event.preventDefault(); const s=document.getElementById('live_mm_slider_master_vol'); if(s){ s.value=Math.max(0, Math.min(2, parseFloat(s.value) + (event.deltaY < 0 ? 0.05 : -0.05))); MasterMixManager.setMasterMixVolume(s.value); }">
            <label for="live_mm_slider_master_vol" style="font-size:9px; color:#f00; font-weight:bold;">MASTER</label>
            <div class="live-mixer-fader">
                <input type="range" id="live_mm_slider_master_vol" min="0" max="2" step="0.01" value="${state.masterMixVolume ?? 1.0}" style="${sliderStyle} border-color: #f00;" oninput="MasterMixManager.setMasterMixVolume(this.value);" aria-label="Master Volume">
                <div id="live_mm_vu_master" class="ascii-vu-meter vu-vertical" aria-label="Master output level"></div>
            </div>
            <div id="live_mm_master_v" style="${valStyle} color:#f00;">${(state.masterMixVolume ?? 1.0).toFixed(2)}</div>
        </div>`;

        state.inputs.forEach(i => {
            html += `<div style="${stripStyle} border-top:2px solid #0ff;" onwheel="event.preventDefault(); const s=document.getElementById('live_mm_slider_in_${i.id}'); if(s){ s.value=Math.max(0, Math.min(2, parseFloat(s.value) + (event.deltaY < 0 ? 0.05 : -0.05))); InputManager.setVolume(${i.id}, s.value); }">
                <label for="live_mm_slider_in_${i.id}" style="font-size:9px; color:#0ff; font-weight:bold;">${i.name || `IN ${i.id+1}`}</label>
                <div class="live-mixer-fader">
                    <input type="range" id="live_mm_slider_in_${i.id}" min="0" max="2" step="0.01" value="${i.volume}" style="${sliderStyle}" oninput="InputManager.setVolume(${i.id}, this.value);" aria-label="Input ${i.id+1} Volume">
                    <div id="live_mm_vu_in_${i.id}" class="ascii-vu-meter vu-vertical" aria-label="Input ${i.id+1} capture level"></div>
                </div>
                <div id="live_mm_in_v_${i.id}" style="${valStyle}">${i.volume.toFixed(2)}</div>
                <div style="display:flex; gap:2px; margin:2px 0;">
                    <button id="live_mm_mute_in_${i.id}" class="small" style="${btnMuteStyle} background:${!i.monitor ? '#f00' : '#222'}; color:${!i.monitor ? '#000' : '#fff'};" onclick="InputManager.toggleMonitor(${i.id})">M</button>
                </div>
            </div>`;
        });

        state.loops.forEach((l, idx) => {
            const color = l.audioBuffer ? '#0f0' : '#444';
            html += `<div style="${stripStyle} border-top:2px solid ${color};" onwheel="event.preventDefault(); const s=document.getElementById('live_mm_slider_l_${idx}'); if(s){ s.value=Math.max(0, Math.min(2, parseFloat(s.value) + (event.deltaY < 0 ? 0.05 : -0.05))); UIManager.setLoopVolume(${idx}, s.value); }">
                <label for="live_mm_slider_l_${idx}" style="font-size:9px; color:${color}; font-weight:bold;">L ${idx+1}</label>
                <div class="live-mixer-fader">
                    <input type="range" id="live_mm_slider_l_${idx}" min="0" max="2" step="0.01" value="${l.volume}" style="${sliderStyle}" oninput="UIManager.setLoopVolume(${idx}, this.value);" aria-label="Loop ${idx+1} Volume">
                    <div id="live_mm_vu_l_${idx}" class="ascii-vu-meter vu-vertical" aria-label="Loop ${idx+1} output level"></div>
                </div>
                <div id="live_mm_l_v_${idx}" style="${valStyle}">${l.volume.toFixed(2)}</div>
                <div style="display:flex; gap:2px; margin:2px 0;">
                    <button id="live_mm_mute_l_${idx}" class="small" style="${btnMuteStyle} background:${l.muted ? '#f00' : '#222'}; color:${l.muted ? '#000' : '#fff'};" onclick="LoopManager.toggleMute(${idx})">M</button>
                    <button id="live_mm_solo_l_${idx}" class="small" style="${btnMuteStyle} background:${(state.soloState.active && state.soloState.loopId === idx) ? '#ff0' : '#222'}; color:${(state.soloState.active && state.soloState.loopId === idx) ? '#000' : '#fff'};" onclick="SoloManager.toggleSolo(${idx})">S</button>
                </div>
            </div>`;
        });
        
        if (typeof DroneSynth !== 'undefined') {
            DroneSynth.instances.forEach(d => {
                const label = (d.id < 10 && state.keyMapping.kbd[20 + d.id]) ? state.keyMapping.kbd[20 + d.id].toUpperCase() : `D${d.id+1}`;
                html += `<div style="${stripStyle} border-top:2px solid #f0f;" onwheel="event.preventDefault(); const s=document.getElementById('live_mm_slider_d_${d.id}'); if(s){ s.value=Math.max(0, Math.min(1.0, parseFloat(s.value) + (event.deltaY < 0 ? 0.05 : -0.05))); DroneSynth.setParam(${d.id}, 'volume', s.value); }">
                    <label for="live_mm_slider_d_${d.id}" style="font-size:9px; color:#f0f; font-weight:bold;">DRONE ${label}</label>
                    <div class="live-mixer-fader">
                        <input type="range" id="live_mm_slider_d_${d.id}" min="0" max="1.0" step="0.01" value="${d.params.volume}" style="${sliderStyle}" oninput="DroneSynth.setParam(${d.id}, 'volume', this.value);" aria-label="Drone ${d.id+1} Volume">
                        <div id="live_mm_vu_d_${d.id}" class="ascii-vu-meter vu-vertical" aria-label="Drone ${d.id+1} output level"></div>
                    </div>
                    <div id="live_mm_d_v_${d.id}" style="${valStyle}">${d.params.volume.toFixed(2)}</div>
                    <div style="display:flex; gap:2px; margin:2px 0;">
                        <button id="live_mm_mute_d_${d.id}" class="small" style="${btnMuteStyle} background:${d.muted ? '#f00' : '#222'}; color:${d.muted ? '#000' : '#fff'};" onclick="DroneSynth.toggleMute(${d.id})">M</button>
                        <button id="live_mm_solo_d_${d.id}" class="small" style="${btnMuteStyle} background:${(typeof DroneSynth !== 'undefined' && DroneSynth.soloInstanceId === d.id) ? '#ff0' : '#222'}; color:${(typeof DroneSynth !== 'undefined' && DroneSynth.soloInstanceId === d.id) ? '#000' : '#fff'};" onclick="DroneSynth.toggleSolo(${d.id})">S</button>
                    </div>
                </div>`;
            });
        }
        state.samplers.forEach((s, idx) => {
            const color = s.buffer ? '#08f' : '#444';
            html += `<div style="${stripStyle} border-top:2px solid ${color};" onwheel="event.preventDefault(); const sl=document.getElementById('live_mm_slider_s_${idx}'); if(sl){ sl.value=Math.max(0, Math.min(2, parseFloat(sl.value) + (event.deltaY < 0 ? 0.05 : -0.05))); SamplerManager.setVolume(${idx}, sl.value); }">
                <label for="live_mm_slider_s_${idx}" style="font-size:9px; color:${color}; font-weight:bold;">S ${idx+1}</label>
                <div class="live-mixer-fader">
                    <input type="range" id="live_mm_slider_s_${idx}" min="0" max="2" step="0.01" value="${s.volume}" style="${sliderStyle}" oninput="SamplerManager.setVolume(${idx}, this.value);" aria-label="Sampler ${idx+1} Volume">
                    <div id="live_mm_vu_s_${idx}" class="ascii-vu-meter vu-vertical" aria-label="Sampler ${idx+1} output level"></div>
                </div>
                <div id="live_mm_s_v_${idx}" style="${valStyle}">${s.volume.toFixed(2)}</div>
                <div style="display:flex; gap:2px; margin:2px 0;">
                    <button id="live_mm_mute_s_${idx}" class="small" style="${btnMuteStyle} background:${s.muted ? '#f00' : '#222'}; color:${s.muted ? '#000' : '#fff'};" onclick="SamplerManager.toggleMute(${idx})">M</button>
                    <button id="live_mm_solo_s_${idx}" class="small" style="${btnMuteStyle} background:${(SamplerManager.soloId === idx) ? '#ff0' : '#222'}; color:${(SamplerManager.soloId === idx) ? '#000' : '#fff'};" onclick="SamplerManager.toggleSolo(${idx})">S</button>
                </div>
            </div>`;
        });
        
        html += `</div>`;
        container.innerHTML = html;
    }
    }
    window.AionLiveMixerMarkup=snapshot=>{
        const input=snapshot.mixer?.inputs?.find(strip=>strip.inputId===0);
        const fader=Number(input?.fader??1),master=Number(snapshot.masterGain??0);
        state.inputs=input?[{id:0,name:'INPUT 0',volume:Number.isFinite(fader)?fader:1,monitor:!input.mute}]:[];
        const drones=Array.isArray(snapshot.drones)?snapshot.drones:[];
        DroneSynth.instances=drones.map(d=>({
            id:Number.isInteger(d?.id)?d.id:0,
            params:{volume:Number.isFinite(Number(d?.params?.volume))?Number(d.params.volume):0},
            muted:!!d?.muted
        }));
        DroneSynth.soloInstanceId=Number.isInteger(snapshot.droneSoloId)
            ?snapshot.droneSoloId
            :(drones.find(d=>d&&d.solo)?.id??-1);
        state.keyMapping={kbd:{}};
        const samplers=Array.isArray(snapshot.samplers)?snapshot.samplers:[];
        state.samplers=samplers.map((s,idx)=>({
            ...(s||{}),
            id:Number.isInteger(s?.id)?s.id:idx,
            volume:Number.isFinite(Number(s?.volume))?Number(s.volume):0,
            muted:!!s?.muted,
            buffer:!!s?.hasClip
        }));
        SamplerManager.soloId=Number.isInteger(snapshot.soloId)
            ?snapshot.soloId
            :samplers.findIndex(s=>s&&s.solo);
        state.masterMixVolume=Number.isFinite(master)?master:0;
        state.loops=snapshot.tracks.map((t,id)=>({...t,id,audioBuffer:t.length>0}));
        state.soloState={active:snapshot.tracks.some(t=>t.solo),loopId:snapshot.tracks.findIndex(t=>t.solo)};
        const container={};MasterMixManager.renderLive(container);return container.innerHTML;
    };
    const liveDroneState=(value,isRecording)=>{
        const raw=typeof value==='string'?value:'';
        const known=['stopped','armed','playing','stopping'].includes(raw);
        const stateKey=isRecording?'recording':(known?raw:'empty');
        const color=raw==='playing'?'#0f0':isRecording?'#f00':raw==='armed'?'#ff0':raw==='stopping'?'#ffaa00':raw==='stopped'?'#0ff':'#444';
        const label=raw?raw.toUpperCase():'UNKNOWN';
        return {state:known?raw:'',stateKey,label,color};
    };
    window.AionLiveDroneState=drone=>liveDroneState(drone?.state,!!drone?.isRecording);
    const liveDroneModelNames=['Analog','Kick','Snare','Metal','Texture','Natural'];
    const liveDroneModelName=value=>{
        const numeric=Number(value);
        return Number.isInteger(numeric)&&numeric>=0&&numeric<liveDroneModelNames.length
            ?liveDroneModelNames[numeric]:'Analog';
    };
    window.AionLiveDroneMarkup=drone=>{
        const escape=SamplerManager.escapeHTML;
        const id=Number.isInteger(drone?.id)?drone.id:0;
        const info=liveDroneState(drone?.state,!!drone?.isRecording),key=String(id+1);
        const name=String(drone?.name||`Drone ${key}`);
        const modelName=liveDroneModelName(drone?.params?.model);
        return `<div class="synth-instance-wrapper" data-state="${info.stateKey}" id="live-drone-inst-${id}" style="border: 1px solid ${info.color}; margin-bottom: 5px; min-height: 120px; box-sizing: border-box; display: flex; flex-direction: column; overflow: hidden;">
            <div style="display: flex; flex-direction: column; gap: 4px; flex: 1; min-width: 0;">
                <div class="loop-header" style="display:flex; justify-content:space-between; align-items:center; padding: 8px; min-height: 44px; background: rgba(0,20,20,0.6); border-bottom: 1px dashed ${info.color}; cursor: pointer;">
                    <div style="display:flex; align-items:center; gap: 8px; overflow: hidden; flex: 1;">
                        <strong style="color:${info.color}; font-size:12px; pointer-events:none;">[D${key}]</strong>
                        <span style="color: ${info.color}; font-size: 11px; font-family: 'Courier New', monospace; pointer-events:none;">${escape(name)}</span>
                    </div>
                    <span class="live-state-text" style="color: ${info.color}; font-size: 10px; font-weight:bold; pointer-events:none;">${info.label}</span>
                </div>
                <div style="padding: 4px; display: flex; justify-content: flex-start; flex-direction: column; gap: 3px; min-height: 24px; min-width: 0;">
                    <div style="display:flex;align-items:center;gap:4px;min-width:0;">
                        <span style="font-size:9px;color:#888;font-weight:bold;">PRST:</span>
                        <select id="live-drone-preset-${id}" data-live-drone-preset="${id}" style="flex:1;min-width:0;height:20px;font-size:9px;background:#000;color:#0f0;border:1px solid #333;" title="Recall a drone synth preset (synth parameters only; notes, chain and transport stay)" aria-label="Drone ${key} Preset"><option value="">-- PRESET --</option></select>
                        <span data-live-drone-model="${id}" style="font-size:9px;color:#0ff;white-space:nowrap;">${modelName}</span>
                    </div>
                    <div data-live-drone-controls="${id}" style="display:flex;gap:4px;align-items:flex-end;min-width:0;" aria-label="Drone ${key} performance controls"></div>
                    <div id="live-drone-fx-toggles_${id}" data-drone-fx-links role="group" aria-label="Drone ${key} effects" style="display:flex; flex-wrap:wrap; gap:5px; margin-top:2px;"></div>
                </div>
            </div>
        </div>`;
    };
    window.AionLoopEffectsMarkup=(track,prefix)=>UIManager.generateEffectsControlsHTML({effects:{},signalChain:'QCATFODBVKZGH'},track,prefix);
    window.AionLiveLoopMarkup=snapshot=>snapshot.tracks.map((t,i)=>UIManager.generateLiveLoopHTML({...t,name:'',effects:{reverse:!!t.reverse},signalChain:t.signalChain??'QCATFODBVKZG'},i));
    window.AionLivePanelState=snapshot=>{
        const tracks=Array.isArray(snapshot?.tracks)?snapshot.tracks:[];
        const samplers=Array.isArray(snapshot?.samplers)?snapshot.samplers:[];
        const drones=Array.isArray(snapshot?.drones)?snapshot.drones:[];
        state.loops=tracks;
        state.samplers=samplers.map(s=>({...(s||{}),state:s?.state??(s?.hasClip?'stopped':'empty')}));
        state.masterRecording=!!snapshot?.masterRecording||!!snapshot?.masterRecordActive||snapshot?.masterRecordState==='starting'||snapshot?.masterRecordState==='recording'||snapshot?.masterRecordState==='stopping';
        DroneSynth.instances=drones.map(d=>({...(d||{}),isRecording:!!d?.isRecording}));
        DroneSynth.soloInstanceId=Number.isInteger(snapshot?.droneSoloId)
            ?snapshot.droneSoloId
            :(drones.find(d=>d&&d.solo)?.id??-1);
        const hadObject=Object.prototype.hasOwnProperty.call(window,'DroneSynth');
        const previous=window.DroneSynth;
        window.DroneSynth=DroneSynth;
        try{UIManager.updateLivePerformanceState();}
        finally{
            if(hadObject)window.DroneSynth=previous;
            else{try{delete window.DroneSynth;}catch{window.DroneSynth=undefined;}}
        }
    };
    // Preserved reference sampler pad markup (resources/ui/Modules/loopTracks.js
    // SamplerManager.renderUI) with native data-attribute handlers. Only the
    // already-rendered reference controls are reproduced: same IDs, classes,
    // labels and order. Reverse/normalize dispatch through the shared sampler
    // request once a clip is loaded; the VU tap has no native sampler meter yet.
    const samplerKeys = ['A','S','D','F','G','H','J','K','L','Ç'];
    const samplerMeta = sampler => {
        if (!sampler.hasClip) return {label:'EMPTY', color:'#555', action:'PLAY', state:'empty'};
        if (sampler.playing) return {label:'PLAYING', color:'#0f0', action:'STOP', state:'playing'};
        return {label:'READY', color:'#08f', action:'PLAY', state:'stopped'};
    };
    window.AionSamplerMeta = sampler => {
        const meta = samplerMeta(sampler);
        const duration = sampler.hasClip && sampler.clipSampleRate > 0 ? sampler.clipFrames / sampler.clipSampleRate : 0;
        return {...meta, active:meta.state === 'playing', canPlay:!!sampler.hasClip, duration};
    };
    window.AionSamplerMarkup = samplers => {
        const samplerDefault=window.AionTrackFx?.index&&window.AionTrackFx?.defaultOrder
            ?window.AionTrackFx.defaultOrder(window.AionTrackFx.index(window.AionTrackFx.trackSupportedLetters))
            :'';
        return samplers.map(sampler => {
        const id = sampler.id, meta = window.AionSamplerMeta(sampler);
        const escape = SamplerManager.escapeHTML;
        const disabled = meta.canPlay ? '' : 'disabled';
        const durationLabel = meta.duration > 0 ? `${meta.duration.toFixed(2)} SEC` : 'NO SAMPLE';
        return `<article class="sampler-track" id="sampler-track-${id}" data-state="${meta.state}" style="--sampler-color:${meta.color};">
            <header class="sampler-track-header">
                <button type="button" class="sampler-play-toggle" data-sampler-action="${id}" ${disabled} aria-label="${meta.action} sampler ${id + 1}" aria-pressed="${meta.active}">${meta.action}</button>
                <div class="sampler-track-identity">
                    <input type="text" data-sampler-name="${id}" value="${escape(sampler.name)}" maxlength="48" aria-label="Sampler ${id + 1} name">
                </div>
                <button type="button" data-sampler-load="${id}" class="small btn-orange sampler-load-button" title="Load audio into sampler ${id + 1}">LOAD</button>
                <div class="sampler-track-status" aria-live="polite"><span class="sampler-key">[S${id + 1} · ${samplerKeys[id]}]</span><span>STATE</span><strong data-sampler-status>${meta.label}</strong></div>
            </header>
            <div class="sampler-track-body">
                <div class="sampler-wave-wrap">
                    <div class="track-signal-pair sampler-signal">
                        <canvas id="samp-wave-${id}" width="180" height="24" aria-label="Sampler ${id + 1} waveform"></canvas>
                        <div id="sampler-vu-${id}" class="ascii-vu-meter" aria-label="Sampler ${id + 1} output level is not available in the native build" aria-disabled="true"></div>
                    </div>
                    <div class="sampler-wave-meta"><span data-sampler-duration>${durationLabel}</span><span class="sampler-loop-badge" data-sampler-loop-badge ${sampler.looping ? '' : 'hidden'}>LOOP</span></div>
                </div>
                <div class="sampler-parameter-grid">
                    <label class="sampler-parameter">VOL <output id="samp_vol_${id}">${sampler.volume.toFixed(2)}</output><input id="samp-vol-slider-${id}" data-sampler-param="volume" data-sampler-id="${id}" type="range" min="0" max="2" step="0.01" value="${sampler.volume}" aria-label="Sampler ${id + 1} volume"></label>
                    <label class="sampler-parameter">PAN <output id="samp_pan_${id}">${sampler.pan}</output><input data-sampler-param="pan" data-sampler-id="${id}" type="range" min="0" max="10" step="1" value="${sampler.pan}" aria-label="Sampler ${id + 1} pan"></label>
                    <label class="sampler-parameter">SPEED <output id="samp_spd_${id}">${sampler.speed.toFixed(2)}</output><input data-sampler-param="speed" data-sampler-id="${id}" type="range" min="0.1" max="4.0" step="0.01" value="${sampler.speed}" aria-label="Sampler ${id + 1} speed"></label>
                </div>
                <div class="sampler-action-grid">
                    <button type="button" class="small sampler-mode-control ${sampler.muted ? 'is-active' : ''}" data-sampler-mute="${id}" aria-pressed="${sampler.muted}">${sampler.muted ? 'UNMUTE' : 'MUTE'}</button>
                    <button type="button" class="small sampler-mode-control ${sampler.solo ? 'is-active' : ''}" data-sampler-solo="${id}" aria-pressed="${sampler.solo}">SOLO</button>
                    <button type="button" class="small sampler-mode-control ${sampler.looping ? 'is-active' : ''}" data-sampler-loop="${id}" ${disabled} aria-pressed="${sampler.looping}">LOOP</button>
                    <button type="button" class="small sampler-transform-button" data-sampler-reverse="${id}" ${disabled}>REVERSE</button>
                    <button type="button" class="small sampler-transform-button" data-sampler-normalize="${id}" ${disabled}>NORMALIZE</button>
                </div>
                <div class="loop-track-fx-toolbar sampler-fx-toolbar" data-sampler-fx-toolbar="${id}">
                    <div class="loop-track-fx-group">
                        <button type="button" class="small" data-sampler-fx-open="${id}" title="Go to Sampler FX Controls">FX</button>
                        <select data-sampler-full-preset="${id}" aria-label="Load Complete Sampler FX Preset" title="Load Complete Sampler FX Preset"><option value="">FULL PRESET</option></select>
                        <select data-sampler-chain-preset="${id}" aria-label="Apply Sampler FX Preset" title="Load chain order only; keep current effect settings"><option value="">CHAIN PRESET</option></select>
                        <input type="text" data-sampler-chain="${id}" maxlength="256" value="${escape(String(sampler.signalChain ?? samplerDefault))}" aria-label="Sampler FX Chain" title="Manual FX Chain — Q/C/T/F/O/D/B/K/Z/G available; unsupported positions stay metadata" placeholder="QCATFODBVKZG">
                        <a href="#mod-sync" class="mixin-link" data-sampler-mixin-link="${id}">mixin time: 2s</a>
                    </div>
                    <span class="input-fx-links loop-track-fx-group" data-sampler-fx-links="${id}" role="group" aria-label="Sampler ${id + 1} effect toggles"></span>
                </div>
            </div>
        </article>`;
    }).join('');
    };
    window.AionLiveSamplerMarkup=(sampler,index=0)=>{
        const id=Number.isInteger(sampler?.id)?sampler.id:index;
        const meta=window.AionSamplerMeta(sampler);
        const stateName=typeof sampler?.state==='string'?sampler.state:meta.state;
        const name=String(sampler?.name||`Sampler ${id+1}`);
        const escape=SamplerManager.escapeHTML;
        return `<div class="synth-instance-wrapper" data-state="${escape(stateName)}" id="live-sampler-inst-${id}" style="border: 1px solid ${meta.color}; margin-bottom: 5px; height: 120px; box-sizing: border-box; display: flex; flex-direction: column; overflow: hidden;">
            <div style="display: flex; flex-direction: column; gap: 4px; flex: 1; min-width: 0;">
                <div class="loop-header" style="display:flex; justify-content:space-between; align-items:center; padding: 8px; min-height: 44px; background: rgba(0,20,20,0.6); border-bottom: 1px dashed ${meta.color}; cursor: pointer;">
                    <div style="display:flex; align-items:center; gap: 8px; overflow: hidden; flex: 1;">
                        <strong style="color:${meta.color}; font-size:12px; pointer-events:none;">[S${id+1}]</strong>
                        <span style="color: ${meta.color}; font-size: 11px; font-family: 'Courier New', monospace; pointer-events:none;">${escape(name)}</span>
                    </div>
                    <span class="live-state-text" style="color: ${meta.color}; font-size: 10px; font-weight:bold; pointer-events:none;">[${escape(meta.label)}]</span>
                </div>
                <div style="padding: 4px; display: flex; justify-content: flex-start; flex-direction: column; min-height: 24px;">
                </div>
            </div>
        </div>`;
    };
    window.AionSamplerKeys = samplerKeys;
    window.AionSyncMarkup = snapshot => {
        state.syncEnabled=snapshot.syncMode!==0;state.bars=snapshot.syncBars;state.timeSig={num:snapshot.syncNum};
        SyncMarkup.renderTimelineMarkers();
    };
    window.AionLoopMarkup = (snapshot, mode) => {
        state.globalOverdubMode = mode === 'overdub'; state.globalSubstituteMode = mode === 'substitute';
        state.loops = snapshot.tracks.map(t => ({...t, duration: t.length / snapshot.sampleRate, playbackRate: t.playbackRate ?? 1, startDelay: t.startDelay ?? 0, pan: t.pan ?? 5,
            audioBuffer: t.length > 0, undoStack: Array(t.undoCount||0), redoStack: Array(t.redoCount||0), effects: {reverse:!!t.reverse}, signalChain: t.signalChain??'QCATFODBVKZG', name: t.name??''}));
        return state.loops.map((t, i) => UIManager.generateLoopHTML({...t, id:i}, i));
    };
})();

// Stationary-row repaint guard. The caller may skip AionDrawWaveform when the
// returned plan is the same object it supplied. Active or live rows return null
// so their animation is never cached. A plan stores only scalar inputs and the
// current immutable peaks reference, never PCM or a copy; a different canvas,
// generation, state, waveform id, progress, peaks, logical size, DPR or backing
// size returns a fresh plan. The renderer itself is unchanged and still owns all drawing.
window.AionWaveformRepaintPlan=(cvs,loop,progress,live,generation,previous)=>{
    if(live||(loop.state!=='empty'&&loop.state!=='stopped'))return null;
    const dpr=window.devicePixelRatio||1,w=Math.max(1,cvs.clientWidth),h=Math.max(1,cvs.clientHeight);
    const width=Math.round(w*dpr),height=Math.round(h*dpr);
    if(previous&&previous.canvas===cvs&&previous.generation===generation&&previous.state===loop.state&&previous.waveformId===loop.waveformId&&previous.progress===progress&&previous.peaks===loop.wavePeaks&&previous.dpr===dpr&&previous.width===w&&previous.height===h&&previous.backingWidth===width&&previous.backingHeight===height&&cvs.width===width&&cvs.height===height)return previous;
    return {canvas:cvs,generation,state:loop.state,waveformId:loop.waveformId,progress,peaks:loop.wavePeaks,dpr,width:w,height:h,backingWidth:width,backingHeight:height};
};

// Original committed-waveform renderer; dimensions match the original HiDPI canvas.
window.AionDrawWaveform=(cvs,loop,progress,live=null)=>{
    const state={syncMode:live?.syncMode,liveRecordAnalyser:live?{getFloatTimeDomainData:out=>out.set(live.samples)}:null,liveRecordAnalyserData:live?Float32Array.from(live.samples):null};
    const now=live?.now??0,SyncManager={getBarDuration:()=>live?.barDuration??0};
    const dpr=window.devicePixelRatio||1,w=Math.max(1,cvs.clientWidth),h=Math.max(1,cvs.clientHeight);
    const width=Math.round(w*dpr),height=Math.round(h*dpr);
    if(cvs.width!==width)cvs.width=width;if(cvs.height!==height)cvs.height=height;
    const ctx=cvs.getContext('2d'),playheadX=Math.floor(progress*w);
    ctx.resetTransform();ctx.scale(dpr,dpr);ctx.clearRect(0,0,w,h);
                // Draw Waveform
                if (loop.wavePeaks) {
                    const peaks = loop.wavePeaks;
                    const amp = h;

                    let waveColor = '#666';
                    if (loop.state === 'recording') waveColor = '#f00';
                    else if (loop.state === 'overdubbing') waveColor = '#f0f';
                    else if (loop.state === 'armed') waveColor = '#ff0';
                    else if (loop.state === 'substituting') waveColor = '#00cccc';
                    else if (loop.state === 'multiplying') waveColor = '#ffaa00';
                    else if (loop.state === 'queued') waveColor = '#0088aa';
                    else if (loop.state === 'playing') waveColor = '#0f0';
                    else if (loop.state === 'stopped') waveColor = '#888';
                    else if (loop.state === 'stopping') waveColor = '#0a0';

                    // Draw dim waveform for full width (unplayed portion)
                    ctx.globalAlpha = 0.35;
                    ctx.fillStyle = waveColor;
                    for (let i = 0; i < w && peaks.length; i++) {
                        const peakIdx = Math.floor(i / w * peaks.length);
                        const mag = peaks[peakIdx];
                        const hBar = Math.max(1, mag * amp);
                        const y = (h - hBar) / 2;
                        ctx.fillRect(i, y, 1, hBar);
                    }

                    // Draw bright waveform for played portion (up to playhead)
                    ctx.globalAlpha = 1.0;
                    for (let i = 0; i < playheadX && i < w && peaks.length; i++) {
                        const peakIdx = Math.floor(i / w * peaks.length);
                        const mag = peaks[peakIdx];
                        const hBar = Math.max(1, mag * amp);
                        const y = (h - hBar) / 2;
                        ctx.fillRect(i, y, 1, hBar);
                    }
                    ctx.globalAlpha = 1.0;
                } else if ((loop.state === 'recording' || loop.state === 'overdubbing' || loop.state === 'substituting' || loop.state === 'multiplying') && state.liveRecordAnalyser) {
                    // Live input waveform — oscilloscope-style trace
                    const analyser = state.liveRecordAnalyser;
                    const data = state.liveRecordAnalyserData;
                    analyser.getFloatTimeDomainData(data);
                    const mid = h / 2;
                    const step = data.length / w;

                    // Draw filled waveform shape (symmetric around center)
                    let waveColor = '#f00';
                    if (loop.state === 'overdubbing') waveColor = '#f0f';
                    else if (loop.state === 'substituting') waveColor = '#00cccc';
                    else if (loop.state === 'multiplying') waveColor = '#ffaa00';
                    ctx.fillStyle = waveColor;
                    ctx.globalAlpha = 0.6;
                    for (let i = 0; i < w; i++) {
                        const idx = Math.floor(i * step);
                        const v = data[idx] || 0;
                        const barH = Math.max(1, Math.abs(v) * h);
                        ctx.fillRect(i, mid - barH / 2, 1, barH);
                    }
                    // Draw center line trace on top
                    ctx.globalAlpha = 1.0;
                    ctx.strokeStyle = waveColor;
                    ctx.lineWidth = 1;
                    ctx.beginPath();
                    for (let i = 0; i < w; i++) {
                        const idx = Math.floor(i * step);
                        const v = data[idx] || 0;
                        const y = mid - v * (h * 0.5);
                        if (i === 0) ctx.moveTo(i, y);
                        else ctx.lineTo(i, y);
                    }
                    ctx.stroke();
                    // Bar boundary markers — rolling window so user sees approaching bar lines
                    if (state.syncMode === 'dynamic' && loop.graph && loop.graph.startTime) {
                        const barDur = SyncManager.getBarDuration();
                        if (barDur > 0) {
                            const elapsed = now - loop.graph.startTime;
                            const visibleBars = 4;
                            const windowDur = visibleBars * barDur;
                            // Align window start to bar boundary, keep playhead in right half
                            const windowStart = Math.max(0, Math.floor(elapsed / windowDur) * windowDur);
                            const windowEnd = windowStart + windowDur;
                            ctx.strokeStyle = 'rgba(255, 255, 0, 0.45)';
                            ctx.lineWidth = 1;
                            for (let b = 1; b < visibleBars; b++) {
                                const barTime = windowStart + b * barDur;
                                const barX = ((barTime - windowStart) / windowDur) * w;
                                ctx.beginPath();
                                ctx.moveTo(barX, 0);
                                ctx.lineTo(barX, h);
                                ctx.stroke();
                            }
                            // Bar count labels at top
                            ctx.fillStyle = 'rgba(255, 255, 0, 0.6)';
                            ctx.font = '8px monospace';
                            const startBar = Math.round(windowStart / barDur);
                            for (let b = 0; b <= visibleBars; b++) {
                                const barX = (b / visibleBars) * w;
                                ctx.fillText(`${startBar + b}`, barX + 2, 8);
                            }
                        }
                    }
                }

    if(loop.state!=='empty'){ctx.fillStyle='#fff';ctx.fillRect(playheadX,0,1,h);}
};
