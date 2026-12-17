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
        // The only new area is native input configuration, inside the original INPUT MIXER.
        input.innerHTML = `<div class="mixer-row input-track-row" style="display:block">
            <div class="mixer-label">NATIVE AUDIO INPUT · INPUT 0</div>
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
        const inputFxPanel=document.createElement('div');
        inputFxPanel.id='native-input-fx-panel';
        inputFxPanel.className='retro-module';
        inputFxPanel.dataset.fxScope='input';
        inputFxPanel.dataset.inputId='0';
        inputFxPanel.style.cssText='grid-column:1 / -1;display:none;border-color:#4fd';
        inputFxPanel.innerHTML=`<div class="module-header" style="color:#4fd"><span id="native-input-fx-title">INPUT 0 — INPUT FX (InputId 0)</span><span style="font-size:10px">INPUT FX SCOPE · NOT LOOP TRACK FX</span></div>
            <div class="module-content">
            <div class="mixer-label">INPUT 0 · INPUT FX SLOT, NATIVE EQ, COMPRESSOR, DELAY, DRIVE, REVERB, DUSK &amp; PRESETS</div>
            <div style="display:flex; flex-wrap:wrap; gap:5px; align-items:center;">
                <label>SLOT <select id="native-input-fx-slot" aria-label="Input FX slot"><option value="0">FX 1</option><option value="1">FX 2</option><option value="2">FX 3</option><option value="3">FX 4</option></select></label>
                <label>EQ ON <input id="native-input-eq-enabled" type="checkbox" aria-label="Input EQ enabled"></label>
                <label>LOW CUT <input id="native-input-eq-lcFreq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="20" aria-label="Input EQ low cut frequency"><output id="native-input-eq-lcFreq-value">20</output></label>
                <label>BAND Hz <input id="native-input-eq-p1Freq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="1000" aria-label="Input EQ first band frequency"><output id="native-input-eq-p1Freq-value">1000</output></label>
                <label>BAND dB <input id="native-input-eq-p1Gain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ first band gain"><output id="native-input-eq-p1Gain-value">0.0</output></label>
                <label>HIGH CUT <input id="native-input-eq-hcFreq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="20000" aria-label="Input EQ high cut frequency"><output id="native-input-eq-hcFreq-value">20000</output></label>
                <label>LS Hz <input id="native-input-eq-lsFreq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="100" aria-label="Input EQ low shelf frequency"><output id="native-input-eq-lsFreq-value">100</output></label>
                <label>LS dB <input id="native-input-eq-lsGain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ low shelf gain"><output id="native-input-eq-lsGain-value">0.0</output></label>
                <label>B1 Q <input id="native-input-eq-p1Q" class="mixer-slider" type="range" min="0.1" max="10" step="0.01" value="0.707" aria-label="Input EQ first band Q"><output id="native-input-eq-p1Q-value">0.71</output></label>
                <label>B2 Hz <input id="native-input-eq-p2Freq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="500" aria-label="Input EQ second band frequency"><output id="native-input-eq-p2Freq-value">500</output></label>
                <label>B2 dB <input id="native-input-eq-p2Gain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ second band gain"><output id="native-input-eq-p2Gain-value">0.0</output></label>
                <label>B2 Q <input id="native-input-eq-p2Q" class="mixer-slider" type="range" min="0.1" max="10" step="0.01" value="0.707" aria-label="Input EQ second band Q"><output id="native-input-eq-p2Q-value">0.71</output></label>
                <label>B3 Hz <input id="native-input-eq-p3Freq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="1000" aria-label="Input EQ third band frequency"><output id="native-input-eq-p3Freq-value">1000</output></label>
                <label>B3 dB <input id="native-input-eq-p3Gain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ third band gain"><output id="native-input-eq-p3Gain-value">0.0</output></label>
                <label>B3 Q <input id="native-input-eq-p3Q" class="mixer-slider" type="range" min="0.1" max="10" step="0.01" value="0.707" aria-label="Input EQ third band Q"><output id="native-input-eq-p3Q-value">0.71</output></label>
                <label>B4 Hz <input id="native-input-eq-p4Freq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="2000" aria-label="Input EQ fourth band frequency"><output id="native-input-eq-p4Freq-value">2000</output></label>
                <label>B4 dB <input id="native-input-eq-p4Gain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ fourth band gain"><output id="native-input-eq-p4Gain-value">0.0</output></label>
                <label>B4 Q <input id="native-input-eq-p4Q" class="mixer-slider" type="range" min="0.1" max="10" step="0.01" value="0.707" aria-label="Input EQ fourth band Q"><output id="native-input-eq-p4Q-value">0.71</output></label>
                <label>B5 Hz <input id="native-input-eq-p5Freq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="4000" aria-label="Input EQ fifth band frequency"><output id="native-input-eq-p5Freq-value">4000</output></label>
                <label>B5 dB <input id="native-input-eq-p5Gain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ fifth band gain"><output id="native-input-eq-p5Gain-value">0.0</output></label>
                <label>B5 Q <input id="native-input-eq-p5Q" class="mixer-slider" type="range" min="0.1" max="10" step="0.01" value="0.707" aria-label="Input EQ fifth band Q"><output id="native-input-eq-p5Q-value">0.71</output></label>
                <label>B6 Hz <input id="native-input-eq-p6Freq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="8000" aria-label="Input EQ sixth band frequency"><output id="native-input-eq-p6Freq-value">8000</output></label>
                <label>B6 dB <input id="native-input-eq-p6Gain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ sixth band gain"><output id="native-input-eq-p6Gain-value">0.0</output></label>
                <label>B6 Q <input id="native-input-eq-p6Q" class="mixer-slider" type="range" min="0.1" max="10" step="0.01" value="0.707" aria-label="Input EQ sixth band Q"><output id="native-input-eq-p6Q-value">0.71</output></label>
                <label>HS Hz <input id="native-input-eq-hsFreq" class="mixer-slider" type="range" min="10" max="22000" step="1" value="5000" aria-label="Input EQ high shelf frequency"><output id="native-input-eq-hsFreq-value">5000</output></label>
                <label>HS dB <input id="native-input-eq-hsGain" class="mixer-slider" type="range" min="-24" max="24" step="0.1" value="0" aria-label="Input EQ high shelf gain"><output id="native-input-eq-hsGain-value">0.0</output></label>
                <span style="flex-basis:100%;height:0;"></span>
                <label>COMP ON <input id="native-input-compressor-enabled" type="checkbox" aria-label="Input Compressor enabled"></label>
                <label>COMP PRESET <select id="native-input-compressor-preset" aria-label="Input Compressor preset"><option value="">-- CUSTOM --</option><option value="default">default</option><option value="modern">modern</option><option value="drums">drums</option><option value="guitar">guitar</option><option value="vocals">vocals</option><option value="soft">soft</option><option value="hard">hard</option><option value="sustain">sustain</option><option value="parallel-crush">parallel-crush</option><option value="gentle-glide">gentle-glide</option><option value="snap">snap</option></select></label>
                <label>THRESHOLD <input id="native-input-compressor-threshold" class="mixer-slider" type="range" min="-100" max="0" step="1" value="-16" aria-label="Input Compressor threshold"><output id="native-input-compressor-threshold-value">-16.00</output></label>
                <label>RATIO <input id="native-input-compressor-ratio" class="mixer-slider" type="range" min="1" max="20" step="0.1" value="4" aria-label="Input Compressor ratio"><output id="native-input-compressor-ratio-value">4.00</output></label>
                <label>KNEE <input id="native-input-compressor-knee" class="mixer-slider" type="range" min="0" max="40" step="1" value="10" aria-label="Input Compressor knee"><output id="native-input-compressor-knee-value">10.00</output></label>
                <label>ATTACK <input id="native-input-compressor-attack" class="mixer-slider" type="range" min="0" max="1" step="0.001" value="0.01" aria-label="Input Compressor attack"><output id="native-input-compressor-attack-value">0.010</output></label>
                <label>RELEASE <input id="native-input-compressor-release" class="mixer-slider" type="range" min="0.01" max="1" step="0.01" value="0.15" aria-label="Input Compressor release"><output id="native-input-compressor-release-value">0.15</output></label>
                <label>MAKEUP GAIN <input id="native-input-compressor-gain" class="mixer-slider" type="range" min="0" max="20" step="0.1" value="2" aria-label="Input Compressor makeup gain"><output id="native-input-compressor-gain-value">2.00</output></label>
                <label>MIX <input id="native-input-compressor-mix" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="1" aria-label="Input Compressor mix"><output id="native-input-compressor-mix-value">1.00</output></label>
                <span style="flex-basis:100%;height:0;"></span>
                <label>DELAY ON <input id="native-input-delay-enabled" type="checkbox" aria-label="Input Delay enabled"></label>
                <label>DELAY PRESET <select id="native-input-delay-preset" aria-label="Input Delay preset"><option value="">-- CUSTOM --</option><option value="default">default</option><option value="slapback">slapback</option><option value="dotted8th">dotted8th</option><option value="dub">dub</option><option value="infinite">infinite</option><option value="ping-pong">ping-pong</option><option value="short-ambience">short-ambience</option><option value="tape-echo">tape-echo</option><option value="rhythmic">rhythmic</option></select></label>
                <label>TIME <input id="native-input-delay-time" class="mixer-slider" type="range" min="0.01" max="4" step="0.01" value="0.375" aria-label="Input Delay time"><output id="native-input-delay-time-value">0.38</output></label>
                <label>REPS <input id="native-input-delay-repetitions" class="mixer-slider" type="range" min="0" max="10" step="1" value="4" aria-label="Input Delay repetitions"><output id="native-input-delay-repetitions-value">4.00</output></label>
                <label>DAMP <input id="native-input-delay-damp" class="mixer-slider" type="range" min="200" max="20000" step="100" value="3000" aria-label="Input Delay damp"><output id="native-input-delay-damp-value">3000.00</output></label>
                <label>MIX <input id="native-input-delay-mix" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="0.4" aria-label="Input Delay mix"><output id="native-input-delay-mix-value">0.40</output></label>
                <label>PAN SPD <input id="native-input-delay-panSpeed" class="mixer-slider" type="range" min="0" max="5" step="0.1" value="0" aria-label="Input Delay pan speed"><output id="native-input-delay-panSpeed-value">0.00</output></label>
                <label>PAN DPT <input id="native-input-delay-panDepth" class="mixer-slider" type="range" min="0" max="1" step="0.1" value="0.8" aria-label="Input Delay pan depth"><output id="native-input-delay-panDepth-value">0.80</output></label>
                <label><input id="native-input-delay-sync" type="checkbox" aria-label="Input Delay sync"> SYNC</label>
                <span style="flex-basis:100%;height:0;"></span>
                <label>DRIVE ON <input id="native-input-drive-enabled" type="checkbox" aria-label="Input Drive enabled"></label>
                <label>DRIVE PRESET <select id="native-input-drive-preset" aria-label="Input Drive preset"><option value="">-- CUSTOM --</option><option value="default">default</option><option value="tube-warmth">tube-warmth</option><option value="analog-edge">analog-edge</option><option value="console-slam">console-slam</option><option value="bit-crush">bit-crush</option><option value="tape-saturate">tape-saturate</option></select></label>
                <label>AMOUNT <input id="native-input-drive-amount" class="mixer-slider" type="range" min="0" max="100" step="1" value="40" aria-label="Input Drive amount"><output id="native-input-drive-amount-value">40.00</output></label>
                <label>SHAPE <input id="native-input-drive-shape" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="0.5" aria-label="Input Drive shape"><output id="native-input-drive-shape-value">0.50</output></label>
                <label>TONE <input id="native-input-drive-tone" class="mixer-slider" type="range" min="200" max="20000" step="100" value="4000" aria-label="Input Drive tone"><output id="native-input-drive-tone-value">4000.00</output></label>
                <label>VOLUME <input id="native-input-drive-volume" class="mixer-slider" type="range" min="0" max="1.5" step="0.01" value="0.8" aria-label="Input Drive volume"><output id="native-input-drive-volume-value">0.80</output></label>
                <label>MIX <input id="native-input-drive-mix" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="1" aria-label="Input Drive mix"><output id="native-input-drive-mix-value">1.00</output></label>
                <span style="flex-basis:100%;height:0;"></span>
                <label>REVERB ON <input id="native-input-reverb-enabled" type="checkbox" aria-label="Input Reverb enabled"></label>
                <label>REVERB PRESET <select id="native-input-reverb-preset" aria-label="Input Reverb preset"><option value="">-- CUSTOM --</option><option value="small">small</option><option value="studio">studio</option><option value="medium">medium</option><option value="large">large</option><option value="hall">hall</option><option value="plate">plate</option><option value="bright-plate">bright-plate</option><option value="spring">spring</option><option value="cathedral">cathedral</option><option value="washed-out">washed-out</option><option value="tight-drum">tight-drum</option><option value="ambient-cloud">ambient-cloud</option><option value="dark-cave">dark-cave</option><option value="dub-space">dub-space</option><option value="vocal-room">vocal-room</option><option value="garage">garage</option><option value="shimmer-hall">shimmer-hall</option></select></label>
                <label>VOL <input id="native-input-reverb-volume" class="mixer-slider" type="range" min="0.1" max="3" step="0.01" value="1" aria-label="Input Reverb volume"><output id="native-input-reverb-volume-value">1.00</output></label>
                <label>MIX <input id="native-input-reverb-mix" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="0.15" aria-label="Input Reverb mix"><output id="native-input-reverb-mix-value">0.15</output></label>
                <label>DUR <input id="native-input-reverb-duration" class="mixer-slider" type="range" min="0.1" max="5" step="0.1" value="1.2" aria-label="Input Reverb duration"><output id="native-input-reverb-duration-value">1.20</output></label>
                <label>DECAY <input id="native-input-reverb-decay" class="mixer-slider" type="range" min="0.1" max="5" step="0.1" value="1.8" aria-label="Input Reverb decay"><output id="native-input-reverb-decay-value">1.80</output></label>
                <label>DAMP <input id="native-input-reverb-damp" class="mixer-slider" type="range" min="500" max="20000" step="100" value="20000" aria-label="Input Reverb damp"><output id="native-input-reverb-damp-value">20000.00</output></label>
                <label>PREDLY <input id="native-input-reverb-predelay" class="mixer-slider" type="range" min="0" max="0.25" step="0.005" value="0" aria-label="Input Reverb predelay"><output id="native-input-reverb-predelay-value">0.00</output></label>
                <span style="flex-basis:100%;height:0;"></span>
                <label>DUSK ON <input id="native-input-dusk-enabled" type="checkbox" aria-label="Input Dusk enabled"></label>
                <label>DUSK PRESET <select id="native-input-dusk-preset" aria-label="Input Dusk preset"><option value="">-- CUSTOM --</option><option value="default">default</option><option value="shimmer-pad">shimmer-pad</option><option value="ghost-choir">ghost-choir</option><option value="horror-drone">horror-drone</option><option value="glitch-verb">glitch-verb</option><option value="deep-space">deep-space</option><option value="eerie-whisper">eerie-whisper</option><option value="frozen-texture">frozen-texture</option></select></label>
                <label>TIME <input id="native-input-dusk-time" class="mixer-slider" type="range" min="10" max="5000" step="10" value="1500" aria-label="Input Dusk time"><output id="native-input-dusk-time-value">1500.00</output></label>
                <label>G.MIX <input id="native-input-dusk-grainMix" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="0.2" aria-label="Input Dusk grain mix"><output id="native-input-dusk-grainMix-value">0.20</output></label>
                <label>G.SIZE <input id="native-input-dusk-grainSize" class="mixer-slider" type="range" min="0.01" max="1" step="0.01" value="0.5" aria-label="Input Dusk grain size"><output id="native-input-dusk-grainSize-value">0.50</output></label>
                <label>HAUNT <input id="native-input-dusk-haunt" class="mixer-slider" type="range" min="0" max="880" step="1" value="0" aria-label="Input Dusk haunt"><output id="native-input-dusk-haunt-value">0.00</output></label>
                <label>SHIM <input id="native-input-dusk-shimmer" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="0" aria-label="Input Dusk shimmer"><output id="native-input-dusk-shimmer-value">0.00</output></label>
                <label>V.MIX <input id="native-input-dusk-verbMix" class="mixer-slider" type="range" min="0" max="1" step="0.01" value="0.4" aria-label="Input Dusk verb mix"><output id="native-input-dusk-verbMix-value">0.40</output></label>
                <label>PAN SPD <input id="native-input-dusk-panSpeed" class="mixer-slider" type="range" min="0" max="5" step="0.1" value="0" aria-label="Input Dusk pan speed"><output id="native-input-dusk-panSpeed-value">0.00</output></label>
                <label>PAN DPT <input id="native-input-dusk-panDepth" class="mixer-slider" type="range" min="0" max="1" step="0.1" value="0.8" aria-label="Input Dusk pan depth"><output id="native-input-dusk-panDepth-value">0.80</output></label>
                <label>PRESET <select id="native-input-fx-preset" aria-label="Input FX preset"><option value="">-- CUSTOM --</option></select></label>
                <button id="native-input-eq-reset-flat" type="button" class="small" aria-label="Reset selected input EQ slot to flat defaults">RESET FLAT</button>
                <button id="native-input-eq-clear-slot" type="button" class="small" aria-label="Clear selected input FX slot to empty">CLEAR SLOT</button>
                <label>NAME <input id="native-input-fx-preset-name" type="text" maxlength="64" aria-label="Input FX preset name"></label>
                <button id="native-input-fx-preset-save" type="button" class="small">SAVE PRESET</button>
                <button id="native-input-fx-preset-rename" type="button" class="small">RENAME PRESET</button>
                <button id="native-input-fx-preset-duplicate" type="button" class="small">DUPLICATE PRESET</button>
                <button id="native-input-fx-preset-move-up" type="button" class="small">MOVE UP</button>
                <button id="native-input-fx-preset-move-down" type="button" class="small">MOVE DOWN</button>
                <button id="native-input-fx-preset-delete" type="button" class="small">DELETE PRESET</button>
            </div>
            <p style="font-size:11px;color:#888;margin-top:6px;">This tab edits INPUT 0 (InputId 0) FX only, after trim on the WET path. Loop track effects and Reverse stay in the Loop tabs. Native EQ (native:eq), Compressor (native:compressor), Delay (native:delay), Drive (native:drive, fixed distortion kind), Reverb (native:reverb, fixed convolution engine) and Dusk (native:dusk, existing Dusk DSP) are the implemented input effects; other track effects are not yet available on inputs.</p>
            </div>`;
        document.getElementById('fx-controls-container').append(inputFxPanel);
        const output = document.createElement('div'); output.className='mixer-row';
        output.innerHTML=`<label for="native-master" class="mixer-label">VOLUME</label>
            <input id="native-master" class="mixer-slider" type="range" min="0" max="2" step="0.01" value="0" aria-label="Master output volume">
            <output id="native-master-value">MUTED</output>`;
        document.querySelector('#mod-master .module-content').append(output);
        // Explicit performed-master recording. The native processor owns the
        // destination dialog, sample-accurate start/stop, the performed-mix tap
        // and the off-audio WAV writer; this control only orders those commands.
        const masterRecordButton=document.createElement('button');
        masterRecordButton.type='button';
        masterRecordButton.id='native-record-master';
        masterRecordButton.className='std-btn';
        masterRecordButton.textContent='RECORD MASTER';
        masterRecordButton.title='Record the performed input+loop mix plus input 0 and audible loop track DRY/WET stems, excluding metronome/count-in, as unmastered float32 WAVs';
        masterRecordButton.disabled=true;
        const masterRecordStatusLine=document.createElement('p');
        masterRecordStatusLine.id='native-record-master-status';
        masterRecordStatusLine.setAttribute('role','status');
        masterRecordStatusLine.setAttribute('aria-live','polite');
        masterRecordStatusLine.style.cssText='font-size:11px;color:#4fd;margin-top:4px;';
        masterRecordStatusLine.textContent='RECORD MASTER: idle (unmastered float32 master + input 0 + audible loop track DRY/WET stems)';
        const recordMeterLine=document.createElement('p');
        recordMeterLine.id='native-rec-meter';
        recordMeterLine.setAttribute('role','meter');
        recordMeterLine.setAttribute('aria-label','Pre-limiter REC meter');
        recordMeterLine.style.cssText='font-size:11px;color:#ff0;margin:2px 0;';
        recordMeterLine.textContent='REC METER (pre-limiter) | -inf dBFS';
        output.insertAdjacentElement('afterend',masterRecordButton);
        masterRecordButton.insertAdjacentElement('afterend',masterRecordStatusLine);
        masterRecordStatusLine.insertAdjacentElement('afterend',recordMeterLine);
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
        const inputFxSlotSelect=inputFxPanel.querySelector('#native-input-fx-slot');
        const inputEqEnabled=inputFxPanel.querySelector('#native-input-eq-enabled'),inputEqReset=inputFxPanel.querySelector('#native-input-eq-reset-flat'),inputEqClear=inputFxPanel.querySelector('#native-input-eq-clear-slot');
        const inputEqNames=['lcFreq','lsFreq','lsGain','p1Freq','p1Gain','p1Q','p2Freq','p2Gain','p2Q','p3Freq','p3Gain','p3Q','p4Freq','p4Gain','p4Q','p5Freq','p5Gain','p5Q','p6Freq','p6Gain','p6Q','hsFreq','hsGain','hcFreq'];
        const inputEqControls=Object.fromEntries(inputEqNames.map(name=>[name,inputFxPanel.querySelector('#native-input-eq-'+name)]));
        const inputEqOutputs=Object.fromEntries(Object.keys(inputEqControls).map(name=>[name,inputFxPanel.querySelector('#native-input-eq-'+name+'-value')]));
        const inputCompressorEnabled=inputFxPanel.querySelector('#native-input-compressor-enabled');
        const inputCompressorPreset=inputFxPanel.querySelector('#native-input-compressor-preset');
        const inputCompressorNames=['threshold','ratio','knee','attack','release','gain','mix'];
        const inputCompressorControls=Object.fromEntries(inputCompressorNames.map(name=>[name,inputFxPanel.querySelector('#native-input-compressor-'+name)]));
        const inputCompressorOutputs=Object.fromEntries(Object.keys(inputCompressorControls).map(name=>[name,inputFxPanel.querySelector('#native-input-compressor-'+name+'-value')]));
        const inputDelayEnabled=inputFxPanel.querySelector('#native-input-delay-enabled');
        const inputDelayPreset=inputFxPanel.querySelector('#native-input-delay-preset');
        const inputDelaySync=inputFxPanel.querySelector('#native-input-delay-sync');
        const inputDelayNames=['time','repetitions','damp','mix','panSpeed','panDepth'];
        const inputDelayControls=Object.fromEntries(inputDelayNames.map(name=>[name,inputFxPanel.querySelector('#native-input-delay-'+name)]));
        const inputDelayOutputs=Object.fromEntries(Object.keys(inputDelayControls).map(name=>[name,inputFxPanel.querySelector('#native-input-delay-'+name+'-value')]));
        const inputDriveEnabled=inputFxPanel.querySelector('#native-input-drive-enabled');
        const inputDrivePreset=inputFxPanel.querySelector('#native-input-drive-preset');
        const inputDriveNames=['amount','shape','tone','volume','mix'];
        const inputDriveControls=Object.fromEntries(inputDriveNames.map(name=>[name,inputFxPanel.querySelector('#native-input-drive-'+name)]));
        const inputDriveOutputs=Object.fromEntries(Object.keys(inputDriveControls).map(name=>[name,inputFxPanel.querySelector('#native-input-drive-'+name+'-value')]));
        const inputReverbEnabled=inputFxPanel.querySelector('#native-input-reverb-enabled');
        const inputReverbPreset=inputFxPanel.querySelector('#native-input-reverb-preset');
        const inputReverbNames=['volume','mix','duration','decay','damp','predelay'];
        const inputReverbControls=Object.fromEntries(inputReverbNames.map(name=>[name,inputFxPanel.querySelector('#native-input-reverb-'+name)]));
        const inputReverbOutputs=Object.fromEntries(Object.keys(inputReverbControls).map(name=>[name,inputFxPanel.querySelector('#native-input-reverb-'+name+'-value')]));
        const inputDuskEnabled=inputFxPanel.querySelector('#native-input-dusk-enabled');
        const inputDuskPreset=inputFxPanel.querySelector('#native-input-dusk-preset');
        const inputDuskNames=['time','grainMix','grainSize','haunt','shimmer','verbMix','panSpeed','panDepth'];
        const inputDuskControls=Object.fromEntries(inputDuskNames.map(name=>[name,inputFxPanel.querySelector('#native-input-dusk-'+name)]));
        const inputDuskOutputs=Object.fromEntries(Object.keys(inputDuskControls).map(name=>[name,inputFxPanel.querySelector('#native-input-dusk-'+name+'-value')]));
        const inputFxPresetSelect=inputFxPanel.querySelector('#native-input-fx-preset'),inputFxPresetName=inputFxPanel.querySelector('#native-input-fx-preset-name');
        const inputFxPresetSave=inputFxPanel.querySelector('#native-input-fx-preset-save'),inputFxPresetDelete=inputFxPanel.querySelector('#native-input-fx-preset-delete');
        const inputFxPresetRename=inputFxPanel.querySelector('#native-input-fx-preset-rename'),inputFxPresetDuplicate=inputFxPanel.querySelector('#native-input-fx-preset-duplicate');
        const inputFxPresetMoveUp=inputFxPanel.querySelector('#native-input-fx-preset-move-up'),inputFxPresetMoveDown=inputFxPanel.querySelector('#native-input-fx-preset-move-down');
        const inputPanValue=input.querySelector('#native-input-pan-value'),inputMute=input.querySelector('#native-input-mute');
        const inputSolo=input.querySelector('#native-input-solo'),monitorLevel=input.querySelector('#native-monitor-level');
        const monitorLevelValue=input.querySelector('#native-monitor-level-value'),inputMeterLine=input.querySelector('#native-input-meter');
        const inputCaptureIndicator=input.querySelector('#native-input-capture-indicator'),inputCaptureWarning=input.querySelector('#native-input-capture-warning');
        const autoPlay = document.getElementById('autoPlayAfterRecord');
        const metroButton=document.getElementById('metronomeBtn'),metroVolume=document.getElementById('metronomeVol'),metroLabel=metroButton.textContent.trim();
        const globalUndo=document.getElementById('btnGlobalUndo'),globalRedo=document.getElementById('btnGlobalRedo');
        const enable = element => {element.disabled=false;element.title=element.getAttribute('aria-label')||element.textContent.trim();};
        [master,monitor,inputSource,inputLoopTap,inputTrim,inputFader,inputPan,inputMute,inputSolo,monitorLevel,autoPlay,metroButton,metroVolume,inputEqEnabled,inputEqReset,inputEqClear,inputCompressorEnabled,inputCompressorPreset,inputDelayEnabled,inputDelayPreset,inputDelaySync,inputDriveEnabled,inputDrivePreset,inputReverbEnabled,inputReverbPreset,inputDuskEnabled,inputDuskPreset,inputFxSlotSelect,...Object.values(inputEqControls),...Object.values(inputCompressorControls),...Object.values(inputDelayControls),...Object.values(inputDriveControls),...Object.values(inputReverbControls),...Object.values(inputDuskControls),inputFxPresetSelect,inputFxPresetName,inputFxPresetSave,inputFxPresetRename,inputFxPresetDuplicate,inputFxPresetMoveUp,inputFxPresetMoveDown,inputFxPresetDelete].forEach(enable);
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
                custom.value='';custom.textContent='-- CUSTOM --';inputFxPresetSelect.appendChild(custom);
                for(const preset of list){
                    const option=document.createElement('option');
                    option.value=String(preset.id);option.textContent=String(preset.name);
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
        const bindTabs=(buttonClass,panelClass,ids)=>{
            const buttons=[...document.querySelectorAll(buttonClass)];
            buttons.forEach((button,i)=>{enable(button);button.addEventListener('click',()=>{
                document.querySelectorAll(panelClass).forEach(p=>p.classList.remove('active'));
                buttons.forEach(b=>b.classList.remove('active'));
                document.getElementById(ids[i]).classList.add('active');button.classList.add('active');
                if(ids[i]==='ws-live'&&snapshot){createLiveRows(snapshot);refresh();}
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
            const reply=await rpc({operation:'signalChain',action:'preset',track,preset,generation,expiresAt:Date.now()+3000});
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
        // INPUT_FX_SLOT_UI_BEGIN
        let inputFxSlot=0,inputFxSlotEpoch=0,inputDrivePresetSerial=0,inputDrivePresetRejected=null,inputDrivePresetGeneration=null,inputDuskPresetSerial=0,inputDuskPresetRejected=null,inputDuskPresetGeneration=null;
        const inputEqDefaults={lcFreq:20,lsFreq:100,lsGain:0,p1Freq:1000,p1Gain:0,p1Q:.707,p2Freq:500,p2Gain:0,p2Q:.707,p3Freq:1000,p3Gain:0,p3Q:.707,p4Freq:2000,p4Gain:0,p4Q:.707,p5Freq:4000,p5Gain:0,p5Q:.707,p6Freq:8000,p6Gain:0,p6Q:.707,hsFreq:5000,hsGain:0,hcFreq:20000};
        const inputCompressorDefaults={threshold:-16,ratio:4,knee:10,attack:.01,release:.15,gain:2,mix:1};
        const inputDelayDefaults={time:.375,repetitions:4,damp:3000,mix:.4,panSpeed:0,panDepth:.8,sync:0};
        const inputDriveDefaults={amount:40,shape:.5,tone:4000,volume:.8,mix:1};
        const inputReverbDefaults={volume:1,mix:.15,duration:1.2,decay:1.8,damp:20000,predelay:0};
        const inputDuskDefaults={time:1500,grainMix:.2,grainSize:.5,haunt:0,shimmer:0,verbMix:.4,panSpeed:0,panDepth:.8};
        function inputCompressorDigits(name){return name==='attack'?3:2;}
        function showInputEqSlot(strip,slot,preserveFocus){
            const inputEq=strip?.fxSlots?.find(effect=>effect.slot===slot&&effect.backend==='native:eq');
            inputEqEnabled.checked=!!inputEq?.enabled;
            Object.entries(inputEqControls).forEach(([name,control])=>{
                if(!preserveFocus||document.activeElement!==control)control.value=inputEq?.parameters?.[name]??inputEqDefaults[name];
                const digits=name.endsWith('Gain')?1:name.endsWith('Q')?2:0;
                inputEqOutputs[name].textContent=Number(control.value).toFixed(digits);
            });
        }
        function showInputCompressorSlot(strip,slot,preserveFocus){
            const inputCompressor=strip?.fxSlots?.find(effect=>effect.slot===slot&&effect.backend==='native:compressor');
            inputCompressorEnabled.checked=!!inputCompressor?.enabled;
            if(!preserveFocus||document.activeElement!==inputCompressorPreset)
                inputCompressorPreset.value=inputCompressor?.preset??'';
            Object.entries(inputCompressorControls).forEach(([name,control])=>{
                if(!preserveFocus||document.activeElement!==control)control.value=inputCompressor?.parameters?.[name]??inputCompressorDefaults[name];
                inputCompressorOutputs[name].textContent=Number(control.value).toFixed(inputCompressorDigits(name));
            });
        }
        function showInputDelaySlot(strip,slot,preserveFocus){
            const inputDelay=strip?.fxSlots?.find(effect=>effect.slot===slot&&effect.backend==='native:delay');
            inputDelayEnabled.checked=!!inputDelay?.enabled;
            if(!preserveFocus||document.activeElement!==inputDelayPreset)
                inputDelayPreset.value=inputDelay?.preset??'';
            if(!preserveFocus||document.activeElement!==inputDelaySync)
                inputDelaySync.checked=Number(inputDelay?.parameters?.sync??inputDelayDefaults.sync)!==0;
            Object.entries(inputDelayControls).forEach(([name,control])=>{
                if(!preserveFocus||document.activeElement!==control)control.value=inputDelay?.parameters?.[name]??inputDelayDefaults[name];
                inputDelayOutputs[name].textContent=Number(control.value).toFixed(2);
            });
        }
        function showInputDriveSlot(strip,slot,preserveFocus){
            const inputDrive=strip?.fxSlots?.find(effect=>effect.slot===slot&&effect.backend==='native:drive');
            inputDriveEnabled.checked=!!inputDrive?.enabled;
            const generationChanged=inputDrivePresetGeneration!==snapshot?.generation;
            inputDrivePresetGeneration=snapshot?.generation;
            const followNative=inputDrivePresetRejected?.slot===slot
                &&inputDrivePresetRejected.epoch===inputFxSlotEpoch
                &&inputDrivePresetRejected.generation===snapshot?.generation;
            if(!preserveFocus||document.activeElement!==inputDrivePreset||followNative||generationChanged)
                inputDrivePreset.value=inputDrive?.preset??'';
            Object.entries(inputDriveControls).forEach(([name,control])=>{
                if(!preserveFocus||document.activeElement!==control)control.value=inputDrive?.parameters?.[name]??inputDriveDefaults[name];
                inputDriveOutputs[name].textContent=Number(control.value).toFixed(2);
            });
        }
        function showInputReverbSlot(strip,slot,preserveFocus){
            const inputReverb=strip?.fxSlots?.find(effect=>effect.slot===slot&&effect.backend==='native:reverb');
            inputReverbEnabled.checked=!!inputReverb?.enabled;
            if(!preserveFocus||document.activeElement!==inputReverbPreset)
                inputReverbPreset.value=inputReverb?.preset??'';
            Object.entries(inputReverbControls).forEach(([name,control])=>{
                if(!preserveFocus||document.activeElement!==control)control.value=inputReverb?.parameters?.[name]??inputReverbDefaults[name];
                inputReverbOutputs[name].textContent=Number(control.value).toFixed(2);
            });
        }
        function showInputDuskSlot(strip,slot,preserveFocus){
            const inputDusk=strip?.fxSlots?.find(effect=>effect.slot===slot&&effect.backend==='native:dusk');
            inputDuskEnabled.checked=!!inputDusk?.enabled;
            const generationChanged=inputDuskPresetGeneration!==snapshot?.generation;
            inputDuskPresetGeneration=snapshot?.generation;
            const followNative=inputDuskPresetRejected?.slot===slot
                &&inputDuskPresetRejected.epoch===inputFxSlotEpoch
                &&inputDuskPresetRejected.generation===snapshot?.generation;
            if(!preserveFocus||document.activeElement!==inputDuskPreset||followNative||generationChanged)
                inputDuskPreset.value=inputDusk?.preset??'';
            Object.entries(inputDuskControls).forEach(([name,control])=>{
                if(!preserveFocus||document.activeElement!==control)control.value=inputDusk?.parameters?.[name]??inputDuskDefaults[name];
                inputDuskOutputs[name].textContent=Number(control.value).toFixed(2);
            });
        }
        inputFxSlotSelect.addEventListener('change',()=>{
            const value=Number(inputFxSlotSelect.value);
            if(!Number.isInteger(value)||value<0||value>=4){inputFxSlotSelect.value=String(inputFxSlot);return;}
            ++inputFxSlotEpoch;inputDrivePresetRejected=null;inputDuskPresetRejected=null;
            inputFxSlot=value;
            const strip=snapshot?.mixer?.inputs?.[0];
            if(strip){showInputEqSlot(strip,inputFxSlot,false);showInputCompressorSlot(strip,inputFxSlot,false);showInputDelaySlot(strip,inputFxSlot,false);showInputDriveSlot(strip,inputFxSlot,false);showInputReverbSlot(strip,inputFxSlot,false);showInputDuskSlot(strip,inputFxSlot,false);}
        });
        inputEqEnabled.addEventListener('change',()=>{inputFxPresetSelection='';sendMixer({slot:inputFxSlot,backend:'native:eq',enabled:inputEqEnabled.checked},false,'fx');});
        Object.entries(inputEqControls).forEach(([name,control])=>control.addEventListener('input',()=>{
            inputFxPresetSelection='';
            const digits=name.endsWith('Gain')?1:name.endsWith('Q')?2:0;
            inputEqOutputs[name].textContent=Number(control.value).toFixed(digits);
            sendMixer({slot:inputFxSlot,backend:'native:eq',parameters:{[name]:Number(control.value)}},false,'fx');
        }));
        inputEqReset.addEventListener('click',()=>{
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            sendMixer({slot:inputFxSlot,backend:'native:eq',parameters:{...inputEqDefaults}},false,'fx');
        });
        inputEqClear.addEventListener('click',()=>{
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            sendMixer({slot:inputFxSlot,backend:'empty'},false,'fx');
        });
        inputCompressorEnabled.addEventListener('change',()=>{inputFxPresetSelection='';sendMixer({slot:inputFxSlot,backend:'native:compressor',enabled:inputCompressorEnabled.checked},false,'fx');});
        inputCompressorPreset.addEventListener('change',()=>{
            if(!inputCompressorPreset.value)return;
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            sendMixer({slot:inputFxSlot,backend:'native:compressor',preset:inputCompressorPreset.value},false,'fx');
        });
        Object.entries(inputCompressorControls).forEach(([name,control])=>control.addEventListener('input',()=>{
            inputFxPresetSelection='';
            inputCompressorOutputs[name].textContent=Number(control.value).toFixed(inputCompressorDigits(name));
            sendMixer({slot:inputFxSlot,backend:'native:compressor',parameters:{[name]:Number(control.value)}},false,'fx');
        }));
        inputDelayEnabled.addEventListener('change',()=>{inputFxPresetSelection='';sendMixer({slot:inputFxSlot,backend:'native:delay',enabled:inputDelayEnabled.checked},false,'fx');});
        inputDelayPreset.addEventListener('change',()=>{
            if(!inputDelayPreset.value)return;
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            sendMixer({slot:inputFxSlot,backend:'native:delay',preset:inputDelayPreset.value},false,'fx');
        });
        Object.entries(inputDelayControls).forEach(([name,control])=>control.addEventListener('input',()=>{
            inputFxPresetSelection='';
            inputDelayOutputs[name].textContent=Number(control.value).toFixed(2);
            sendMixer({slot:inputFxSlot,backend:'native:delay',parameters:{[name]:Number(control.value)}},false,'fx');
        }));
        inputDelaySync.addEventListener('change',()=>{
            inputFxPresetSelection='';
            sendMixer({slot:inputFxSlot,backend:'native:delay',parameters:{sync:inputDelaySync.checked?1:0}},false,'fx');
        });
        inputDriveEnabled.addEventListener('change',()=>{inputFxPresetSelection='';sendMixer({slot:inputFxSlot,backend:'native:drive',enabled:inputDriveEnabled.checked},false,'fx');});
        inputDrivePreset.addEventListener('change',async()=>{
            const serial=++inputDrivePresetSerial;
            inputDrivePresetRejected=null;
            if(!inputDrivePreset.value)return;
            const slot=inputFxSlot,epoch=inputFxSlotEpoch,generation=snapshot?.generation;
            const preset=inputDrivePreset.value;
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            const reply=await sendMixer({slot,backend:'native:drive',preset},false,'fx');
            if(!reply?.ok&&serial===inputDrivePresetSerial&&epoch===inputFxSlotEpoch
                &&slot===inputFxSlot&&generation===snapshot?.generation){
                // A failed edit no longer owns the focused selector. Restore
                // native state now and keep following polls until the next edit.
                inputDrivePresetRejected={slot,epoch,generation};
                showInputDriveSlot(snapshot?.mixer?.inputs?.[0],slot,true);
            }
        });
        Object.entries(inputDriveControls).forEach(([name,control])=>control.addEventListener('input',()=>{
            inputFxPresetSelection='';
            inputDriveOutputs[name].textContent=Number(control.value).toFixed(2);
            sendMixer({slot:inputFxSlot,backend:'native:drive',parameters:{[name]:Number(control.value)}},false,'fx');
        }));
        inputReverbEnabled.addEventListener('change',()=>{inputFxPresetSelection='';sendMixer({slot:inputFxSlot,backend:'native:reverb',enabled:inputReverbEnabled.checked},false,'fx');});
        inputReverbPreset.addEventListener('change',()=>{
            if(!inputReverbPreset.value)return;
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            sendMixer({slot:inputFxSlot,backend:'native:reverb',preset:inputReverbPreset.value},false,'fx');
        });
        Object.entries(inputReverbControls).forEach(([name,control])=>control.addEventListener('input',()=>{
            inputFxPresetSelection='';
            inputReverbOutputs[name].textContent=Number(control.value).toFixed(2);
            sendMixer({slot:inputFxSlot,backend:'native:reverb',parameters:{[name]:Number(control.value)}},false,'fx');
        }));
        inputDuskEnabled.addEventListener('change',()=>{inputFxPresetSelection='';sendMixer({slot:inputFxSlot,backend:'native:dusk',enabled:inputDuskEnabled.checked},false,'fx');});
        inputDuskPreset.addEventListener('change',async()=>{
            const serial=++inputDuskPresetSerial;
            inputDuskPresetRejected=null;
            if(!inputDuskPreset.value)return;
            const slot=inputFxSlot,epoch=inputFxSlotEpoch,generation=snapshot?.generation;
            const preset=inputDuskPreset.value;
            inputFxPresetSelection='';
            showInputFxPresetSelection();
            const reply=await sendMixer({slot,backend:'native:dusk',preset},false,'fx');
            if(!reply?.ok&&serial===inputDuskPresetSerial&&epoch===inputFxSlotEpoch
                &&slot===inputFxSlot&&generation===snapshot?.generation){
                inputDuskPresetRejected={slot,epoch,generation};
                showInputDuskSlot(snapshot?.mixer?.inputs?.[0],slot,true);
            }
        });
        Object.entries(inputDuskControls).forEach(([name,control])=>control.addEventListener('input',()=>{
            inputFxPresetSelection='';
            inputDuskOutputs[name].textContent=Number(control.value).toFixed(2);
            sendMixer({slot:inputFxSlot,backend:'native:dusk',parameters:{[name]:Number(control.value)}},false,'fx');
        }));
        // INPUT_FX_SLOT_UI_END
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
        masterRecordButton.addEventListener('click',async()=>{
            if(!enabled()||!snapshot)return;
            const state=snapshot.masterRecordState||'idle';
            const active=state==='starting'||state==='recording'||state==='stopping';
            error='';
            try{
                const reply=await rpc(active
                    ?{operation:'masterRecord',action:'stop'}
                    :{operation:'masterRecord',action:'start',choose:true,generation:snapshot.generation});
                if(!reply.ok)throw Error(reply.error||'RECORD MASTER was not accepted');
            }catch(e){notify(e.message);}
            refresh();
        });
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
        const stopSession=()=>{mergeNotice.cancel();stutter.cancel();keyboard.cancel();scheduler.enqueue(()=>({action:'stopAll',track:0,value:0}),{stop:true});};
        stopAll.addEventListener('click', stopSession);
        globalUndo.title='Undo Last Action';globalRedo.title='Redo Last Action';
        globalUndo.addEventListener('click',()=>restoreHistory(false));
        globalRedo.addEventListener('click',()=>restoreHistory(true));
        const clearSession=()=>{if(enabled()&&window.confirm('Clear ALL loops and master recordings?')){stutter.cancel();keyboard.cancel();scheduler.reset();command('clearAll',0);}};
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
            history:redo=>restoreHistory(redo),
            multiply:()=>multiply(selected),
            metronome:toggleMetronome,
            clearAll:clearSession,
            stop:stopSession,retrigger:()=>command('retrigger',selected),halfSpeed:()=>halfSpeed(selected)
        });
        document.addEventListener('keydown',e=>keyboard.down(e));
        document.addEventListener('keyup',e=>keyboard.up(e));
        window.addEventListener('blur',()=>keyboard.cancel());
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
                    e.preventDefault();selected=i;main.setPointerCapture(e.pointerId);keyboard.press(i,`pointer:${e.pointerId}`);
                });
                main.addEventListener('pointerup',e=>keyboard.release(`pointer:${e.pointerId}`));
                for(const event of ['pointercancel','lostpointercapture'])main.addEventListener(event,e=>keyboard.release(`pointer:${e.pointerId}`,true));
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
                bind(row.querySelector('.loop-track-delete'),()=>{stutter.cancelTrack(i);keyboard.cancelTrack(i);command('clear',i);});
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
        function createLiveMixer(s) {
            const container=document.getElementById('live-mastermix-container');
            // Original master + InputId 0 strips use the existing masterGain
            // parameter and InputMixer router commands; drones/samplers remain
            // excluded until their native engines and routes exist.
            if(liveMixerRows.length)return;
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
        }
        function createLiveRows(s) {
            createLiveMixer(s);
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
                    if(document.activeElement!==inputTrim){inputTrim.value=strip.trim;inputTrimValue.textContent=Number(strip.trim).toFixed(2);}
                    if(document.activeElement!==inputFader){inputFader.value=strip.fader;inputFaderValue.textContent=Number(strip.fader).toFixed(2);}
                    if(document.activeElement!==inputPan){inputPan.value=strip.pan;inputPanValue.textContent=Number(strip.pan).toFixed(1);}
                    if(document.activeElement!==inputFxSlotSelect)inputFxSlotSelect.value=String(inputFxSlot);
                    inputFxSlotSelect.disabled=!active;
                    showInputEqSlot(strip,inputFxSlot,true);
                    showInputCompressorSlot(strip,inputFxSlot,true);
                    showInputDelaySlot(strip,inputFxSlot,true);
                    showInputDriveSlot(strip,inputFxSlot,true);
                    showInputReverbSlot(strip,inputFxSlot,true);
                    showInputDuskSlot(strip,inputFxSlot,true);
                    inputEqEnabled.disabled=!active;
                    inputEqReset.disabled=!active;
                    inputEqClear.disabled=!active;
                    Object.values(inputEqControls).forEach(control=>{control.disabled=!active;});
                    inputCompressorEnabled.disabled=!active;
                    inputCompressorPreset.disabled=!active;
                    Object.values(inputCompressorControls).forEach(control=>{control.disabled=!active;});
                    inputDelayEnabled.disabled=!active;
                    inputDelayPreset.disabled=!active;
                    inputDelaySync.disabled=!active;
                    Object.values(inputDelayControls).forEach(control=>{control.disabled=!active;});
                    inputDriveEnabled.disabled=!active;
                    inputDrivePreset.disabled=!active;
                    Object.values(inputDriveControls).forEach(control=>{control.disabled=!active;});
                    inputReverbEnabled.disabled=!active;
                    inputReverbPreset.disabled=!active;
                    Object.values(inputReverbControls).forEach(control=>{control.disabled=!active;});
                    inputDuskEnabled.disabled=!active;
                    inputDuskPreset.disabled=!active;
                    Object.values(inputDuskControls).forEach(control=>{control.disabled=!active;});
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
                const inputMeter=snapshot.inputMeter||{},recordMeter=snapshot.recordMeter||{};
                inputMeterLine.textContent=`INPUT METER | ${meterDb(peakOf(inputMeter))}${inputMeter.clipped?' | CLIP':''}`;
                recordMeterLine.textContent=`REC METER (pre-limiter) | ${meterDb(peakOf(recordMeter))}${recordMeter.clipped?' | CLIP':''}`;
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
                masterRecordButton.disabled=!active||choosing;
                masterRecordButton.textContent=recording?'STOP MASTER':'RECORD MASTER';
                masterRecordButton.style.color=recording?'#f00':'#0f0';
                masterRecordButton.setAttribute('aria-pressed',String(recording));
                masterRecordButton.title=recording
                    ?'Stop and finalize the current unmastered master take, input 0 and loop stems'
                    :'Record the performed input+loop mix plus input 0 and audible loop track DRY/WET stems, excluding metronome/count-in, as unmastered float32 WAVs';
                masterRecordStatusLine.textContent=snapshot.masterRecordStatus
                    ||(state==='idle'?'RECORD MASTER: idle (unmastered float32 master + input 0 + audible loop track DRY/WET stems)':state);
                if(snapshot.masterRecordFrames)
                    masterRecordStatusLine.textContent+=' | '+(snapshot.masterRecordSeconds||0).toFixed(1)+' s';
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
                r.row.querySelectorAll('[data-native-control]').forEach(e=>e.disabled=!active);r.name.disabled=false;
                r.main.disabled=!active||t.state==='finalizing'||(t.state==='empty'&&snapshot.freeFrames===0);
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
        async function poll() {
            try {
                const reply=await rpc({operation:'snapshot',knownGeneration:snapshot?.generation??0,knownWaveforms:rows.map(r=>r.waveformId??0)});if(!reply.ok)throw Error(reply.error || 'State unavailable');
                if(!alive)return;
                if(snapshot && reply.generation!==snapshot.generation){scheduler.reset();stutter.cancel();keyboard.cancel();rows.forEach(r=>{r.waveformId=0;r.wavePeaks=null;});}
                if(reply.frame!==lastFrame || reply.generation!==snapshot?.generation){lastFrame=reply.frame;advancedAt=Date.now();}
                snapshot=reply;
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
        window.addEventListener('pagehide',()=>{stutter.cancel();releaseStutter(20);alive=false;scheduler.close();keyboard.cancel();stickyObserver.disconnect();clearTimeout(pollTimer);if(pending)pending.reject(Error('Editor closed'));pending=null;});
        document.title='Aion-Looper';
        poll();
    });
})();
