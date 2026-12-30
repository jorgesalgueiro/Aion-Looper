// Visible-window WebView2 packaged smoke for final Standalone archives.
// Exercises the actual packaged application through the real WebView2 UI and
// shared external CLI: 20 loop cards, no product AudioContext, CLI discovery/
// generation, project name/save/inspect, Inputs & Plugins workspace/input strip,
// original MASTER REC control, fresh-default drone first-click order/link/panel
// behavior (plus explicit-empty/custom orders), drone controls/audio, sampler
// load/play/stop + sampler FX chain/Reverse, loop load + tracker pattern audio,
// REAPER project/media export, and LIVE cards/mixer controls and audio.
// BLOCK_SIZE is checked by the wrapper against the negotiated saved setting;
// native 64/128 processor tests are separate.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { execFileSync } = require('node:child_process');
const delay = ms => new Promise(r => setTimeout(r, ms));

function wavStereo16(rate, frames, leftFreq, rightFreq, amplitude = 0.4) {
  const dataBytes = frames * 4;
  const b = Buffer.alloc(44 + dataBytes);
  b.write('RIFF', 0); b.writeUInt32LE(36 + dataBytes, 4); b.write('WAVE', 8);
  b.write('fmt ', 12); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20);
  b.writeUInt16LE(2, 22); b.writeUInt32LE(rate, 24); b.writeUInt32LE(rate * 4, 28);
  b.writeUInt16LE(4, 32); b.writeUInt16LE(16, 34); b.write('data', 36);
  b.writeUInt32LE(dataBytes, 40);
  for (let i = 0; i < frames; ++i) {
    const l = Math.round(Math.sin(2 * Math.PI * leftFreq * i / rate) * amplitude * 32767);
    const r = Math.round(Math.sin(2 * Math.PI * rightFreq * i / rate) * amplitude * 32767);
    b.writeInt16LE(Math.max(-32768, Math.min(32767, l)), 44 + i * 4);
    b.writeInt16LE(Math.max(-32768, Math.min(32767, r)), 46 + i * 4);
  }
  return b;
}

(async () => {
  let target;
  for (let n = 0; n < 120; n++) {
    try {
      const list = await (await fetch('http://127.0.0.1:9236/json')).json();
      target = list.find(x => x.type === 'page' && x.url.includes('juce.backend'));
      if (target) break;
    } catch {}
    await delay(200);
  }
  assert(target, 'Release WebView not available');
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    ws.addEventListener('open', resolve, { once: true });
    ws.addEventListener('error', reject, { once: true });
  });
  let seq = 0; const waiting = new Map();
  ws.addEventListener('message', e => {
    const x = JSON.parse(e.data);
    if (waiting.has(x.id)) { waiting.get(x.id)(x); waiting.delete(x.id); }
  });
  const cdp = (method, params) => new Promise((resolve, reject) => {
    const id = ++seq, timer = setTimeout(() => reject(Error('CDP timeout')), 15000);
    waiting.set(id, x => { clearTimeout(timer); if (x.error) reject(Error(JSON.stringify(x))); else resolve(x.result); });
    ws.send(JSON.stringify({ id, method, params }));
  });
  const evaluate = expression => cdp('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true })
    .then(x => { if (x.exceptionDetails) throw Error(JSON.stringify(x.exceptionDetails)); return x.result.value; });
  const cli = (...args) => JSON.parse(execFileSync(process.env.AION_CLI_PYTHON,
    [process.env.RELEASE_CLI, '--root', process.env.AION_CLI_DIR, ...args],
    { encoding: 'utf8', timeout: 20000 }));
  const cliOk = (...args) => { const r = cli(...args); assert(r && r.ok, `CLI ${args.join(' ')} rejected: ${JSON.stringify(r)}`); return r; };
  const snapshot = () => evaluate(`(async()=>AionNative.request({operation:'snapshot'}))()`);
  const until = async (what, read, match, limit = 300, interval = 50) => {
    let last;
    for (let n = 0; n < limit; n++) {
      last = await read();
      if (match(last)) return last;
      await delay(interval);
    }
    throw Error('Timed out waiting for ' + what + ': ' + JSON.stringify(last)?.slice(0, 500));
  };
  const waitSnap = (what, match, limit = 300) => until(what, snapshot, match, limit);
  const measurePeak = async (what, limit = 120) => {
    let peak = 0;
    for (let n = 0; n < limit; n++) {
      const s = await snapshot();
      peak = Math.max(peak, Number(s.masterPeak) || 0);
      if (peak > 1e-4) return peak;
      await delay(50);
    }
    throw Error(`${what} produced no master audio (peak ${peak})`);
  };
  const clickTab = async label => {
    await evaluate(`(()=>{const b=[...document.querySelectorAll('.main-tab-btn')].find(x=>new RegExp(${JSON.stringify(label)},'i').test(x.textContent));if(!b)throw Error('tab ${label} missing');b.click();return true;})()`);
  };

  let state;
  for (let n = 0; n < 120; n++) {
    try {
      state = await snapshot();
      if (state?.ok && (await evaluate(`document.querySelectorAll('#loopContainer > div').length`)) === 20) break;
    } catch {}
    await delay(100);
  }
  assert(state?.ok, 'Native snapshot unavailable');
  assert.equal(await evaluate(`document.querySelectorAll('#loopContainer > div').length`), 20);
  assert.equal(await evaluate(`!!window.state?.audioContext`), false);
  assert(state.audioReady, 'Audio engine is not running in the release app');
  const blockSize = Number(process.env.BLOCK_SIZE) || null;
  const instances = cli('instances');
  assert.equal(instances.length, 1);
  assert.equal(cli('status').generation, state.generation);

  // Current accepted workspace inventory and original MASTER REC control.
  assert.equal(await evaluate(`document.querySelectorAll('.main-tab-btn').length`), 5);
  assert.equal(await evaluate(`Array.from(document.querySelectorAll('.main-tab-btn')).some(b=>b.textContent.trim()==='INPUTS & PLUGINS')`), true);
  assert.equal(await evaluate(`(()=>{const b=document.getElementById('masterRecBtn');return !!b&&b.classList.contains('project-master-record')&&!!document.getElementById('masterRecTimeDisplay')&&document.querySelectorAll('#masterRecBtn').length===1;})()`), true);
  assert(Array.isArray(state.pluginLibrary?.entries), 'snapshot exposes the native plugin library');
  await clickTab('INPUTS & PLUGINS');
  await until('Inputs & Plugins workspace active', () => evaluate(`document.getElementById('ws-inputs-plugins')?.classList.contains('active')&&document.getElementById('native-inputs-panel')?.classList.contains('active')`), v => v === true, 200);
  const inputWorkspace = await evaluate(`(()=>{const panel=document.getElementById('native-inputs-panel');return {scan:!!document.getElementById('native-plugin-scan'),strip:!!panel?.querySelector('#mod-input #inputTracksContainer'),trim:!!document.getElementById('native-input-trim'),fx:!!document.getElementById('native-input-fx-open')};})()`);
  assert(inputWorkspace.scan && inputWorkspace.strip && inputWorkspace.trim && inputWorkspace.fx, 'Inputs & Plugins workspace controls: ' + JSON.stringify(inputWorkspace));

  const oldName = state.projectName;
  const oldMaster = state.masterGain;
  const fixtureDir = fs.mkdtempSync(path.join(os.tmpdir(), 'aion-release-fixtures-'));
  const samplerWav = path.join(fixtureDir, 'sampler.wav');
  const loopWav = path.join(fixtureDir, 'loop.wav');
  const trkPath = path.join(fixtureDir, 'tracker.trk');
  const finalArchive = path.join(fixtureDir, 'release-final.aionp');
  fs.writeFileSync(samplerWav, wavStereo16(48000, 24000, 440, 660));
  fs.writeFileSync(loopWav, wavStereo16(48000, 24000, 330, 550));

  try {
    assert(cliOk('parameter', 'masterGain', '0.5'));
    await waitSnap('master gain', s => Math.abs(Number(s.masterGain) - 0.5) < 1e-6);

    // Shared GUI/CLI project name and native project save/inspect.
    await evaluate(`(()=>{const f=document.getElementById('projectName');f.value='Release smoke 20261230';f.dispatchEvent(new Event('input',{bubbles:true}));f.dispatchEvent(new Event('change',{bubbles:true}));f.blur();return true;})()`);
    await until('project name', () => cli('project', 'status'), s => s.projectName === 'Release smoke 20261230');
    const saved = cliOk('project', 'save', '--path', process.env.RELEASE_ARCHIVE);
    assert(saved.ok, JSON.stringify(saved));
    await until('project save', () => cli('project', 'status'), s => !s.projectSaveBusy && s.projectSaveState === 'saved');
    assert(fs.existsSync(process.env.RELEASE_ARCHIVE));
    const inspected = cliOk('project', 'inspect', '--path', process.env.RELEASE_ARCHIVE);
    assert(inspected.ok, JSON.stringify(inspected));

    // Drone controls on the visible WebView.
    await clickTab('DRONE');
    const drone = async id => (await snapshot()).drones[id];
    const initial = await drone(0); assert.equal(initial.state, 'stopped');
    const fxOn = (d, letter) => { const named = {Q:'equalizer',C:'compressor',D:'delay',B:'reverb',K:'dusk',Z:'zigZ',G:'griz'}[letter]; if (named) return !!d.chain?.[named]?.enabled; const i = {T:0,O:1,F:2}[letter]; return !!d.chain?.drives?.[i]?.enabled; };
    // Fresh-default first-click regression: no chain-field typing, presetting or
    // materialization first. Native snapshot and visible links must keep the
    // canonical order through checkbox/panel edits; explicit empty and custom
    // orders are exercised separately below.
    const defaultDroneOrder = 'QCATFODBVKZG';
    const droneFxLabels = ['eQ','Comp','A','disTr','Fuzz','Odrv','Dlay','revB','V','dusK','zigZ','Griz'];
    const readDroneDom = async id => evaluate(`(()=>{const card=document.querySelector('#drone-instances-container [data-drone="${id}"]');if(!card)return null;const links=card.querySelector('[data-drone-fx-links]');const rows=[...(links?.children||[])];return {chain:card.querySelector('[data-drone-chain]')?.value??null,rows:rows.map(h=>{const t=h.querySelector('input'),b=h.querySelector('button');return {label:b?.textContent??null,link:b?.dataset?.droneFxLink??null,unavailable:h.dataset.droneFxUnavailable??null,disabled:!!t?.disabled,checked:!!t?.checked,toggle:t?.dataset?.droneFx??null};})};})()`);
    const waitDroneDom = async (id, match, what) => {
      let last;
      for (let n = 0; n < 120; n++) { last = await readDroneDom(id); if (last && match(last)) return last; await delay(50); }
      throw Error('Timed out waiting for ' + what + ': ' + JSON.stringify(last));
    };
    const awaitDrone = async (id, match, what) => until(what, () => drone(id), match, 240);
    assert.equal(initial.signalChain, defaultDroneOrder, 'fresh default drone exposes canonical signalChain');
    assert.equal(initial.chain?.order, defaultDroneOrder, 'fresh default drone exposes matching native chain order');
    assert(!fxOn(initial, 'Q') && !fxOn(initial, 'C') && !fxOn(initial, 'D') && !fxOn(initial, 'B'), 'fresh default drone effects start disabled');
    let freshDom = await waitDroneDom(0, d => d.chain === defaultDroneOrder && d.rows.length === droneFxLabels.length && JSON.stringify(d.rows.map(r => r.label)) === JSON.stringify(droneFxLabels), 'fresh default drone links');
    assert.equal(freshDom.rows.filter(r => r.toggle).length, 10, 'fresh default drone exposes ten supported effect checkboxes');
    assert.equal(freshDom.rows.filter(r => r.unavailable).length, 2, 'fresh default drone shows A/V placeholders');
    assert(freshDom.rows.filter(r => r.toggle).every(r => !r.disabled && !r.checked), 'fresh default checkboxes start enabled/unchecked');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="Q"]').click()`);
    await awaitDrone(0, d => d.signalChain === defaultDroneOrder && d.chain?.order === defaultDroneOrder && fxOn(d, 'Q'), 'fresh default first Q enable keeps canonical order');
    freshDom = await waitDroneDom(0, d => d.chain === defaultDroneOrder && d.rows.length === droneFxLabels.length && JSON.stringify(d.rows.map(r => r.label)) === JSON.stringify(droneFxLabels) && d.rows.some(r => r.toggle === 'Q' && r.checked), 'fresh default Q checkbox after first click');
    assert.equal(freshDom.rows.find(r => r.toggle === 'Q').checked, true, 'first click checkbox matches native enabled state after polls');
    assert.equal(freshDom.chain, defaultDroneOrder, 'first click leaves canonical chain field intact');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx-link="Q"]').click()`);
    let nav = null;
    for (let n = 0; n < 120; n++) {
      nav = await evaluate(`(()=>{const tab=document.getElementById('native-fx-tab-drone-0');const mount=document.querySelector('#fx-controls-container > [data-fx-scope="drone"][data-drone-id="0"]');const eq=mount?.querySelector('.retro-module[data-effect-key="eq"]');return {tab:!!tab,active:!!tab?.classList.contains('active'),label:tab?.textContent??null,mount:!!mount,display:mount?.style?.display??null,eq:!!eq,visible:!!eq&&eq.getBoundingClientRect().height>0};})()`);
      if (nav?.active && nav.display === 'grid' && nav.visible) break;
      await delay(50);
    }
    assert(nav && nav.tab && nav.active && nav.label === 'Drone 1' && nav.mount && nav.display === 'grid' && nav.eq && nav.visible, 'drone Q link opens the named regular EQ controls panel: ' + JSON.stringify(nav));
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="Q"]').click()`);
    await awaitDrone(0, d => d.signalChain === defaultDroneOrder && d.chain?.order === defaultDroneOrder && !fxOn(d, 'Q'), 'fresh default Q disable keeps canonical order');
    freshDom = await waitDroneDom(0, d => d.chain === defaultDroneOrder && d.rows.length === droneFxLabels.length && JSON.stringify(d.rows.map(r => r.label)) === JSON.stringify(droneFxLabels) && d.rows.some(r => r.toggle === 'Q' && !r.checked), 'fresh default Q checkbox after disable');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="C"]').click()`);
    await awaitDrone(0, d => d.signalChain === defaultDroneOrder && d.chain?.order === defaultDroneOrder && fxOn(d, 'C'), 'fresh default C enable keeps canonical order');
    freshDom = await waitDroneDom(0, d => d.chain === defaultDroneOrder && d.rows.length === droneFxLabels.length && JSON.stringify(d.rows.map(r => r.label)) === JSON.stringify(droneFxLabels) && d.rows.some(r => r.toggle === 'C' && r.checked), 'fresh default C checkbox');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-fx="C"]').click()`);
    await awaitDrone(0, d => d.signalChain === defaultDroneOrder && d.chain?.order === defaultDroneOrder && !fxOn(d, 'C'), 'fresh default C disable keeps canonical order');
    // Explicit empty chain stays empty after reset and effect-only edits.
    assert((await evaluate(`AionNative.request({operation:'drone',action:'chainReset',id:1})`)).ok, 'explicit empty drone fixture accepted');
    await awaitDrone(1, d => d.signalChain === '' && d.chain?.order === '' && Number(d.fxMask) === 0, 'explicit empty drone state');
    await waitDroneDom(1, d => d.chain === '' && d.rows.length === 0, 'explicit empty drone links');
    assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:1,effect:'compressor',enabled:true})`)).ok, 'effect-only edit on explicit empty chain accepted');
    await awaitDrone(1, d => d.signalChain === '' && d.chain?.order === '' && fxOn(d, 'C'), 'explicit empty chain survives effect-only edit');
    await waitDroneDom(1, d => d.chain === '' && d.rows.length === 0, 'explicit empty links after effect-only edit');
    assert((await evaluate(`AionNative.request({operation:'drone',action:'chainReset',id:1})`)).ok, 'explicit empty drone fixture cleared');
    assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:1,order:${JSON.stringify(defaultDroneOrder)}})`)).ok, 'drone 1 canonical default restored');
    await awaitDrone(1, d => d.signalChain === defaultDroneOrder && d.chain?.order === defaultDroneOrder && Number(d.fxMask) === 0, 'drone 1 restored canonical neutral');
    // Custom order preserved through first checkbox click and restore.
    assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:2,order:'CQ'})`)).ok, 'custom drone order fixture accepted');
    await waitDroneDom(2, d => d.chain === 'CQ' && JSON.stringify(d.rows.map(r => r.label)) === JSON.stringify(['Comp','eQ']), 'custom drone order links');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="2"] [data-drone-fx="C"]').click()`);
    await awaitDrone(2, d => d.signalChain === 'CQ' && d.chain?.order === 'CQ' && fxOn(d, 'C'), 'custom order survives first checkbox click');
    await waitDroneDom(2, d => d.chain === 'CQ' && JSON.stringify(d.rows.map(r => r.label)) === JSON.stringify(['Comp','eQ']) && d.rows.some(r => r.toggle === 'C' && r.checked), 'custom order links after first click');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="2"] [data-drone-fx="C"]').click()`);
    await awaitDrone(2, d => d.signalChain === 'CQ' && d.chain?.order === 'CQ' && !fxOn(d, 'C'), 'custom order survives checkbox restore');
    assert((await evaluate(`AionNative.request({operation:'drone',action:'chainSet',id:2,order:${JSON.stringify(defaultDroneOrder)}})`)).ok, 'custom drone order restored');
    await waitDroneDom(2, d => d.chain === defaultDroneOrder && d.rows.length === droneFxLabels.length && d.rows.every(r => !r.toggle || !r.checked), 'custom drone restored canonical');
    const droneHeader = `#drone-instances-container [data-drone="0"] [data-drone-header]`;
    await evaluate(`document.querySelector(${JSON.stringify(droneHeader)}).click()`);
    await until('drone play', () => drone(0), d => d.state === 'playing' || d.state === 'armed');
    await until('drone audible stage', () => drone(0), d => d.state === 'playing', 400);
    const dronePeak = await measurePeak('Drone', 80);
    await evaluate(`document.querySelector(${JSON.stringify(droneHeader)}).click()`);
    await until('drone stop', () => drone(0), d => d.state === 'stopped', 400);
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-clear]').click()`);
    await until('drone pre-generate clear', () => drone(0), d => d.gates.slice(0, d.stepsCount).every(g => g <= 0.5));
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-generate]').click()`);
    const generated = await until('drone generate', () => drone(0), d => d.gates.some(g => g > 0.5));
    assert(generated.gates.some(g => g > 0.5), 'Generator produced no active steps');
    const stepBefore = (await drone(0)).gates[0] > 0.5;
    await until('step UI state', () => evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-step="0"]').classList.contains('muted')`), muted => muted === !stepBefore);
    await evaluate(`(()=>{const pad=document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-step="0"]');const r=pad.getBoundingClientRect();for(const type of ['pointerdown','pointerup'])pad.dispatchEvent(new PointerEvent(type,{bubbles:true,clientX:r.x+5,clientY:r.y+5,pointerId:7}));return true;})()`);
    await until('step gate edit', () => drone(0), d => (d.gates[0] > 0.5) !== stepBefore);
    const pitched = await drone(0);
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-clear]').click()`);
    const cleared = await until('drone clear', () => drone(0), d => d.gates.slice(0, d.stepsCount).every(g => g <= 0.5));
    assert.deepEqual(cleared.steps, pitched.steps, 'CLR must retain step pitches');
    await evaluate(`document.querySelector('#drone-instances-container [data-drone="0"] [data-drone-generate]').click()`);
    const source = await until('source regenerate', () => drone(0), d => d.gates.some(g => g > 0.5));
    await evaluate(`(()=>{const s=document.querySelector('#drone-instances-container [data-drone="1"] [data-drone-copy]');s.value='0';s.dispatchEvent(new Event('change',{bubbles:true}));return true;})()`);
    await until('complete copy', () => drone(1), d => JSON.stringify(d.steps) === JSON.stringify(source.steps) && JSON.stringify(d.gates) === JSON.stringify(source.gates));
    // Sampler load through shared CLI, then actual pad play/stop and audio.
    const loadedSampler = cliOk('sampler', 'load', '0', samplerWav);
    assert(loadedSampler.ok, JSON.stringify(loadedSampler));
    await waitSnap('sampler 0 loaded', s => s.samplers[0].hasClip && s.samplers[0].clipFrames > 0);
    await clickTab('TRACKER');
    await waitSnap('sampler pad visible', s => s.samplers[0].hasClip);
    await until('sampler pad enabled', () => evaluate(`(()=>{const b=document.querySelector('[data-sampler-action="0"]');return b&&!b.disabled;})()`), v => v === true);
    await evaluate(`document.querySelector('[data-sampler-action="0"]').click()`);
    await waitSnap('sampler playing', s => s.samplers[0].playing === true);
    const samplerPeak = await measurePeak('Sampler', 100);
    await evaluate(`document.querySelector('[data-sampler-action="0"]').click()`);
    await waitSnap('sampler stopped', s => s.samplers[0].playing === false);

    // Sampler regular FX chain visible toolbar reflects native chain state; the
    // shared CLI/native path toggles chain Reverse both ways.
    cliOk('sampler', 'chain', '0', 'set', 'QCG');
    await waitSnap('sampler chain order', s => s.samplers[0].signalChain === 'QCG');
    await until('sampler chain field', () => evaluate(`document.querySelector('[data-sampler-chain="0"]')?.value`), v => v === 'QCG');
    await until('sampler reverse checkbox', () => evaluate(`(()=>{const t=document.querySelector('[data-sampler-fx-links="0"] input[data-sampler-fx="reverse"]');return t&&!t.disabled?t.checked:null})()`), v => v === false);
    cliOk('sampler', 'fx', '0', 'reverse', '--on');
    await waitSnap('sampler reverse on', s => s.samplers[0].chain?.reverse === true);
    await until('sampler reverse UI reflects on', () => evaluate(`document.querySelector('[data-sampler-fx-links="0"] input[data-sampler-fx="reverse"]')?.checked`), v => v === true, 200);
    cliOk('sampler', 'fx', '0', 'reverse', '--off');
    await waitSnap('sampler reverse off', s => s.samplers[0].chain?.reverse === false);
    await until('sampler reverse UI reflects off', () => evaluate(`document.querySelector('[data-sampler-fx-links="0"] input[data-sampler-fx="reverse"]')?.checked`), v => v === false, 200);
    await evaluate(`document.querySelector('[data-sampler-fx-open="0"]').click()`);
    await delay(150);
    cliOk('sampler', 'chain', '0', 'reset');
    await waitSnap('sampler chain reset', s => s.samplers[0].signalChain === '');

    // Loop WAV load + tracker pattern ON produces actual loop audio.
    const loadedLoop = cliOk('load', '1', loopWav);
    assert(loadedLoop.ok, JSON.stringify(loadedLoop));
    await waitSnap('loop 0 loaded', s => s.tracks[0].length > 0 && s.tracks[0].state !== 'empty');
    cliOk('tracker', 'set', '0', '--rows', '1', '--data', '{"0_0":"ON"}');
    cliOk('tracker', 'mode', 'pattern');
    cliOk('tracker', 'select', '0');
    await waitSnap('tracker mode selected', s => s.tracker.mode === 'pattern');
    await until('tracker UI song loaded', () => evaluate(`document.getElementById('trackerPatternInfo')?.textContent||''`), v => /1 ROWS/i.test(v), 200);
    await evaluate(`document.getElementById('trackerPatternModeBtn').click()`);
    await until('tracker UI pattern mode', () => evaluate(`document.getElementById('trackerModeState')?.textContent||''`), v => /PATTERN MODE/i.test(v), 200);
    await until('tracker UI status loaded', () => cli('tracker', 'status').tracker, t => t.mode === 'pattern' && t.selectedPattern === 0);
    await delay(250);
    await evaluate(`document.getElementById('trackerPlayBtn').click()`);
    await until('tracker playing', () => cli('tracker', 'status').tracker, t => t.playing === true);
    const trackerPeak = await measurePeak('Tracker', 140);
    await evaluate(`document.getElementById('trackerStopBtn').click()`);
    await until('tracker stopped', () => cli('tracker', 'status').tracker, t => t.playing === false);
    await delay(250);
    const trkSaved = cliOk('tracker', 'save', trkPath);
    assert(fs.existsSync(trkPath) && trkSaved.ok);
    cliOk('tracker', 'load', trkPath);
    await until('tracker reloaded', () => cli('tracker', 'get'), s => s.ok === true);

    // Export check: actual committed stopped loop to REAPER .rpp + media WAV.
    try { cli('loop', 'stop', '1'); } catch {}
    await waitSnap('loop stopped before export', s => s.tracks[0].state === 'stopped' && s.tracks[0].length > 0, 200);
    const reaperPath = path.join(fixtureDir, 'packaged-smoke.rpp');
    const reaper = cliOk('reaper', 'export', '1', '--output', reaperPath);
    assert(reaper.exported === true && reaper.project && reaper.media, 'REAPER export result: ' + JSON.stringify(reaper));
    assert(fs.existsSync(reaperPath) && fs.existsSync(reaper.media) && fs.statSync(reaper.media).size > 44, 'REAPER export produced project and nonempty media WAV');

    // LIVE cards and mixer strips reach the same native owners.
    await clickTab('LIVE');
    await waitSnap('LIVE tab active', s => s.audioReady);
    await delay(300);
    const liveInventory = await snapshot();
    const liveDom = await evaluate(`(()=>{const el=id=>document.getElementById(id);return {
      active:document.getElementById('ws-live').classList.contains('active'),
      master:!!el('live_mm_slider_master_vol'), input:!!el('live_mm_slider_in_0'),
      droneStrip:!!el('live_mm_slider_d_0'), samplerStrip:!!el('live_mm_slider_s_0'),
      loopStrips:document.querySelectorAll('#live-mastermix-container input[type=range][id^=live_mm_slider_l_]').length,
      loopCards:document.querySelectorAll('#live-loops-container > div.loop').length,
      liveDrones:document.querySelectorAll('#live-drones-container > .synth-instance-wrapper').length,
      liveSamplers:document.querySelectorAll('#live-samplers-container > .synth-instance-wrapper').length};})()`);
    assert(liveDom.active && liveDom.master && liveDom.input && liveDom.droneStrip && liveDom.samplerStrip, JSON.stringify(liveDom));
    assert.equal(liveDom.loopStrips, 20);
    assert.equal(liveDom.loopCards, 20);
    assert.equal(liveDom.liveDrones, liveInventory.drones.length);
    assert.equal(liveDom.liveSamplers, liveInventory.samplers.length);

    await evaluate(`(()=>{const s=document.getElementById('live_mm_slider_master_vol');s.value='0.42';s.dispatchEvent(new Event('input',{bubbles:true}));return true;})()`);
    await waitSnap('LIVE master strip', s => Math.abs(Number(s.masterGain) - 0.42) < 1e-6);
    await until('LIVE master mirror', () => evaluate(`Number(document.getElementById('native-master').value)`), v => Math.abs(v - 0.42) < 1e-6);
    cliOk('parameter', 'masterGain', '0.5');
    await waitSnap('LIVE master restore', s => Math.abs(Number(s.masterGain) - 0.5) < 1e-6);

    // LIVE sampler card header toggles playback and produces audio.
    await evaluate(`document.querySelector('#live-sampler-inst-0 .loop-header').click()`);
    await waitSnap('LIVE sampler playing', s => s.samplers[0].playing === true);
    const liveSamplerPeak = await measurePeak('LIVE sampler', 100);
    await evaluate(`document.querySelector('#live-sampler-inst-0 .loop-header').click()`);
    await waitSnap('LIVE sampler stopped', s => s.samplers[0].playing === false);

    // LIVE drone card header toggles playback and produces audio.
    await evaluate(`document.querySelector('#live-drone-inst-0 .loop-header').click()`);
    await until('LIVE drone playing', () => (snapshot()).then(s => s.drones[0]), d => d.state === 'playing' || d.state === 'armed', 400);
    await until('LIVE drone audible', () => (snapshot()).then(s => s.drones[0]), d => d.state === 'playing', 400);
    const liveDronePeak = await measurePeak('LIVE drone', 80);
    await evaluate(`document.querySelector('#live-drone-inst-0 .loop-header').click()`);
    await until('LIVE drone stopped', () => (snapshot()).then(s => s.drones[0]), d => d.state === 'stopped', 400);

    // Final project save with loaded clips/tracker/session state.
    const finalSave = cliOk('project', 'save', '--path', finalArchive);
    assert(finalSave.ok, JSON.stringify(finalSave));
    await until('final project save', () => cli('project', 'status'), s => !s.projectSaveBusy && s.projectSaveState === 'saved');
    assert(fs.existsSync(finalArchive));
    assert(cliOk('project', 'inspect', '--path', finalArchive).ok);

    console.log(`PASS packaged Windows smoke: WebView2, ${blockSize ? blockSize + ' samples' : 'device block'}, 20 cards, no product AudioContext, CLI discovery/generation, GUI project name, native project save/inspect (initial+final), Inputs & Plugins workspace/input strip/plugin library, original MASTER REC control, fresh-default drone first-click Q/C order/links/panel and explicit-empty/custom orders, drone controls/audio (peak ${dronePeak.toFixed(4)}), generation/step edit/pitch-retaining CLR/copy, sampler load/pad play/stop audio (peak ${samplerPeak.toFixed(4)}) + visible chain preset field/Reverse toggle/FX open, loop load + tracker pattern playback audio (peak ${trackerPeak.toFixed(4)}) + .trk save/load, REAPER project/media export, LIVE cards/mixer strips/master mirror/sampler audio (peak ${liveSamplerPeak.toFixed(4)})/drone audio (peak ${liveDronePeak.toFixed(4)}).`);
  } finally {
    await evaluate(`AionNative.request({operation:'setParameter',id:'masterGain',value:${Number(oldMaster) || 0}})`).catch(() => {});
    try { cli('loop', 'stopAll'); } catch {}
    try { cli('sampler', 'stopall'); } catch {}
    try { cli('project', 'name', '--name=' + oldName); } catch {}
    ws.close();
    try { fs.rmSync(fixtureDir, { recursive: true, force: true }); } catch {}
  }
})().then(() => process.exit(0), e => { console.error(e); process.exit(1); });
