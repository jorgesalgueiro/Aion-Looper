// Focused source/presentation regressions for the delivered native LIVE
// drone/sampler containers and mixer strips. Runs directly as a Node
// static/source check; runtime UI, audio and Linux checks are separate.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const root = path.resolve(__dirname, '..');
const read = name => fs.readFileSync(path.join(root, 'resources', 'native', name), 'utf8');

// Existing syntax gate extended to the presentation adapter changed here.
new vm.Script(read('loop-view.js'), { filename: 'loop-view.js' });
new vm.Script(read('equalizer.js'), { filename: 'equalizer.js' });
new vm.Script(read('looper.js'), { filename: 'looper.js' });

// LIVE card markup keeps the original reference IDs/layout and escapes names.
{
  const context = { window: {}, console };
  vm.createContext(context);
  vm.runInContext(read('loop-view.js'), context);
  const api = context.window;

  const drone = api.AionLiveDroneMarkup({
    id: 15,
    name: 'A "B" <tag>',
    state: 'armed',
    signalChain: 'Q'
  });
  assert(drone.includes('id="live-drone-inst-15"'), 'expanded drone id keeps reference card id');
  assert(drone.includes('data-state="armed"'), 'drone card exposes native state');
  assert(drone.includes('[D16]'), 'expanded capacity label is not hardcoded to ten');
  assert(drone.includes('A &quot;B&quot; &lt;tag&gt;'), 'drone names are escaped text');
  assert(drone.includes('id="live-drone-fx-toggles_15"'), 'drone card retains the regular FX link container');
  assert(drone.includes('data-drone-fx-links'), 'drone card shares the common chain-link target');
  assert(drone.includes('data-live-drone-preset="15"'), 'drone card exposes compact instant preset recall');
  assert(drone.includes('data-live-drone-controls="15"'), 'drone card exposes the compact three-control host');
  assert(drone.includes('-- PRESET --'), 'LIVE preset selector keeps the ASCII placeholder');
  assert(drone.includes('>Analog<'), 'LIVE card displays the current model name');
  const naturalDrone = api.AionLiveDroneMarkup({ id: 4, name: 'Skin', state: 'stopped', params: { model: 5 } });
  assert(naturalDrone.includes('>Natural<'), 'LIVE card displays the appended Natural model name');
  assert(!/\son(?:click|change|input)=/i.test(drone), 'drone card contains no inline browser handler');

  // Reference DroneSynth.getStateColor/getStateKey semantics: recording marks
  // stopped drones red and data-state recording, while playing keeps green.
  const recordingDrone = api.AionLiveDroneMarkup({ id: 3, name: 'Rec', state: 'stopped', isRecording: true });
  assert(recordingDrone.includes('data-state="recording"'), 'drone recording state key is exposed');
  assert(recordingDrone.includes('border: 1px solid #f00'), 'stopped recording drone uses the reference red border');
  const playingRecording = api.AionLiveDroneMarkup({ id: 4, name: 'PlayRec', state: 'playing', isRecording: true });
  assert(playingRecording.includes('data-state="recording"'), 'recording state key takes precedence');
  assert(playingRecording.includes('border: 1px solid #0f0'), 'playing color keeps reference precedence over recording');
  assert.deepEqual(
    [api.AionLiveDroneState({ state: 'armed' }).color, api.AionLiveDroneState({ state: 'stopping' }).color, api.AionLiveDroneState({ state: 'playing', isRecording: true }).stateKey],
    ['#ff0', '#ffaa00', 'recording'],
    'native LIVE drone state colors and recording key follow reference precedence'
  );

  // Unknown or missing states are not coerced to stopped/#0ff; the reference
  // getStateColor/getStateKey contract yields #444/empty and shows the source label.
  const plain = value => JSON.parse(JSON.stringify(value));
  assert.deepEqual(
    plain(api.AionLiveDroneState({ state: 'paused' })),
    { state: '', stateKey: 'empty', label: 'PAUSED', color: '#444' },
    'unknown drone state keeps its label with idle color/key'
  );
  assert.deepEqual(
    plain(api.AionLiveDroneState({})),
    { state: '', stateKey: 'empty', label: 'UNKNOWN', color: '#444' },
    'missing drone state uses bounded unknown fallback instead of stopped'
  );
  assert.deepEqual(
    plain(api.AionLiveDroneState({ state: 'paused', isRecording: true })),
    { state: '', stateKey: 'recording', label: 'PAUSED', color: '#f00' },
    'unknown recording drone follows reference recording precedence'
  );
  const unknownDrone = api.AionLiveDroneMarkup({ id: 5, name: 'Mystery "A" <b>', state: 'paused' });
  assert(unknownDrone.includes('data-state="empty"'), 'unknown drone card uses empty data-state');
  assert(unknownDrone.includes('border: 1px solid #444'), 'unknown drone card uses idle border color');
  assert(unknownDrone.includes('>PAUSED<'), 'unknown drone card displays the upper-cased source state');
  assert(unknownDrone.includes('Mystery &quot;A&quot; &lt;b&gt;'), 'unknown drone card still escapes markup text');

  const sampler = api.AionLiveSamplerMarkup({
    id: 9,
    name: 'S<tag>',
    hasClip: true,
    playing: true
  }, 9);
  assert(sampler.includes('id="live-sampler-inst-9"'), 'sampler card keeps reference ID');
  assert(sampler.includes('[S10]'), 'sampler key label stays one-based');
  assert(sampler.includes('[PLAYING]'), 'sampler card shows current state label');
  assert(sampler.includes('S&lt;tag&gt;'), 'sampler names are escaped text');
  assert(!/\son(?:click|change|input)=/i.test(sampler), 'sampler card contains no inline browser handler');

  // Applied projection includes all current drones/samplers, not a fixed ten.
  const tracks = Array.from({ length: 20 }, () => ({ volume: 1, muted: false, solo: false, length: 0 }));
  const drones = Array.from({ length: 12 }, (_, id) => ({
    id,
    params: { volume: id === 11 ? 1.25 : 0.5 },
    muted: id === 3
  }));
  const samplers = Array.from({ length: 12 }, (_, id) => ({
    id,
    volume: id === 11 ? 1.75 : 0.5,
    muted: id === 2,
    solo: id === 4,
    hasClip: id !== 0
  }));
  const mixer = api.AionLiveMixerMarkup({ tracks, drones, samplers, soloId: 4, droneSoloId: 4, masterGain: 0.5 });
  for (let id = 0; id < 12; ++id) {
    assert(mixer.includes(`id="live_mm_slider_d_${id}"`), 'drone mixer strip matches every expanded drone');
    assert(mixer.includes(`id="live_mm_slider_s_${id}"`), 'sampler mixer strip matches every expanded sampler');
    assert(mixer.includes(`id="live_mm_vu_d_${id}"`), 'reference drone meter element stays present');
    assert(mixer.includes(`id="live_mm_vu_s_${id}"`), 'reference sampler meter element stays present');
  }
  assert(mixer.includes('DRONE D1') && mixer.includes('DRONE D12'), 'drone strips keep reference source labels');
  assert(mixer.includes('>S 12<'), 'sampler strips keep reference one-based labels');
  assert(mixer.includes('value="1.25"'), 'drone strip projects actual native volume');
  assert(mixer.includes('value="1.75"'), 'sampler strip projects actual native volume');
  assert(mixer.includes('background:#f00') && mixer.includes('background:#ff0'), 'mute/solo states project into reference strips');
  assert(/id="live_mm_solo_d_4"[^>]*background:#ff0/.test(mixer), 'accepted drone solo projects into the reference LIVE drone strip');
}

// LIVE panel priority includes native drone/sampler states and master recording,
// while the presentation DroneSynth shim never leaks globally.
{
  const classes = new Set();
  const panel = {
    classList: {
      remove(...names) { names.forEach(name => classes.delete(name)); },
      add(...names) { names.forEach(name => classes.add(name)); }
    }
  };
  const context = {
    window: {},
    document: { getElementById: id => id === 'ws-live' ? panel : null },
    console
  };
  vm.createContext(context);
  vm.runInContext(read('loop-view.js'), context);
  const api = context.window;
  const tracks = Array.from({ length: 20 }, () => ({ state: 'stopped' }));
  const panelState = snapshot => {
    classes.clear();
    api.AionLivePanelState({ tracks, drones: [], samplers: [], ...snapshot });
    return [...classes].sort();
  };
  assert.deepEqual(panelState({ drones: [{ id: 0, state: 'armed' }] }), ['live-stopped'], 'unchanged original panel updater does not promote armed drones');
  assert.deepEqual(panelState({ drones: [{ id: 0, state: 'playing' }] }), ['live-playing'], 'drone playing raises panel mode');
  assert.deepEqual(panelState({ drones: [{ id: 0, state: 'playing', isRecording: true }] }), ['live-recording'], 'drone recording raises panel mode');
  assert.deepEqual(panelState({ samplers: [{ id: 0, hasClip: true, state: 'armed' }] }), ['live-armed'], 'sampler armed raises panel mode');
  assert.deepEqual(panelState({ samplers: [{ id: 0, hasClip: true, state: 'playing' }] }), ['live-playing'], 'sampler playing raises panel mode');
  assert.deepEqual(panelState({ tracks: [{ state: 'recording' }, ...tracks.slice(1)], drones: [{ id: 0, state: 'playing' }] }), ['live-recording'], 'recording retains priority over playing sources');
  assert.deepEqual(panelState({ masterRecordState: 'starting', drones: [{ id: 0, state: 'playing' }] }), ['live-recording'], 'master recording start retains top priority');
  assert.deepEqual(panelState({ masterRecordState: 'recording', drones: [{ id: 0, state: 'armed' }] }), ['live-recording'], 'master recording retains top priority');
  assert.deepEqual(panelState({}), ['live-stopped'], 'idle drones/samplers/loops fall back to stopped');
  assert.equal(Object.prototype.hasOwnProperty.call(context.window, 'DroneSynth'), false, 'presentation DroneSynth shim is removed after panel update');
}

// Shared return navigation updates its source closure when the same shared
// drone panel is opened from the LIVE card after the main rack card.
{
  const makeNode = tag => ({
    tag,
    children: [],
    dataset: {},
    style: {},
    textContent: '',
    append(...nodes) { for (const node of nodes) { node.parent = this; this.children.push(node); } },
    addEventListener(type, handler) { (this.listeners ??= {})[type] = handler; },
    setAttribute(name, value) { this[name] = String(value); },
    getAttribute(name) { return this[name] ?? null; },
    querySelector(selector) { return selector === '[data-fx-return]' ? this.children.find(child => child.dataset.fxReturn) ?? null : null; }
  });
  const tabs = [0, 1, 2, 3].map(index => ({ click() { this.clicked = (this.clicked || 0) + 1; } }));
  const context = {
    window: {},
    document: {
      createElement: makeNode,
      querySelectorAll: selector => selector === '.main-tab-btn' ? tabs : null,
      querySelector: () => ({ getBoundingClientRect: () => ({ height: 0 }) })
    },
    console
  };
  vm.createContext(context);
  vm.runInContext(read('equalizer.js'), context);
  const nav = context.window.AionFxNavigation;
  const module = makeNode('div');
  module.header = makeNode('div');
  module.querySelector = selector => selector === '.module-header' ? module.header : null;
  const first = { style: {}, closest: () => null, scrollIntoView() { this.revealed = 'main'; } };
  const second = { style: {}, closest: () => null, scrollIntoView() { this.revealed = 'live'; } };
  nav.addReturn(module, () => first, 'Return to Drone');
  const back = module.header.children[0];
  back.listeners.click({ stopPropagation() {} });
  assert.equal(first.revealed, 'main');
  nav.addReturn(module, () => second, 'Return to Drone LIVE');
  assert.equal(module.header.children.length, 1, 'still one shared return button');
  back.listeners.click({ stopPropagation() {} });
  assert.equal(second.revealed, 'live', 'return destination follows the shared panel origin');
}

// LIVE drone refresh writes raw names into textContent (markup escaping stays
// only in AionLiveDroneMarkup), so quotes and angle brackets display literally.
{
  const context = { window: {}, console };
  vm.createContext(context);
  vm.runInContext(read('loop-view.js'), context);
  const looper = read('looper.js');
  const start = looper.indexOf('        function refreshLiveDrones(');
  const end = looper.indexOf('        function createLiveSamplerCard(', start);
  assert(start >= 0 && end > start, 'refreshLiveDrones source is present');
  const refresh = new Function('liveDroneRows', 'liveDroneId', 'window', 'droneUi', `${looper.slice(start, end)}; return refreshLiveDrones;`);

  const makeEntry = () => ({
    root: { style: {}, dataset: {} },
    header: { style: {} },
    state: { textContent: '', style: {} },
    strong: { style: {} },
    name: { textContent: '', style: {} }
  });
  const rows = new Map([[7, makeEntry()], [8, makeEntry()]]);
  const links = [];
  const liveCards = [];
  const droneUi = { renderLinks: (d, root) => links.push([d.id, root]), refreshLiveCard: (d, entry, source) => liveCards.push([d.id, entry, source]) };
  const refreshLiveDrones = refresh(rows, d => d.id, context.window, droneUi);
  const quoted = 'A "B" <tag> & C';
  const liveSnapshot = { drones: [{ id: 7, name: quoted, state: 'playing' }, { id: 8, state: 'paused' }] };
  refreshLiveDrones(liveSnapshot);

  assert.equal(liveCards.length, 2, 'refresh delegates each LIVE drone card to the shared model/preset/control adapter');
  assert.equal(liveCards[0][0], 7); assert.equal(liveCards[0][2], liveSnapshot);
  assert.equal(rows.get(7).name.textContent, quoted, 'refresh writes raw drone name to textContent without HTML entities');
  assert.equal(rows.get(8).name.textContent, 'Drone 9', 'refresh keeps the one-based fallback name');
  assert.equal(rows.get(7).state.textContent, 'PLAYING', 'known refresh state label is unchanged');
  assert.equal(rows.get(7).root.dataset.state, 'playing', 'known refresh state key is unchanged');
  assert.equal(rows.get(7).root.style.borderColor, '#0f0', 'known refresh state color is unchanged');
  assert.equal(rows.get(8).root.dataset.state, 'empty', 'unknown refresh state uses empty data-state');
  assert.equal(rows.get(8).root.style.borderColor, '#444', 'unknown refresh state uses idle color');
  assert.equal(rows.get(8).state.textContent, 'PAUSED', 'unknown refresh state keeps its upper-cased label');
  assert.equal(links.length, 2, 'refresh still renders shared chain links for each drone');
  assert(!looper.includes(".replace(/\"/g,'&quot;')"), 'drone refresh does not inject HTML entities into textContent');
}

// Source ownership checks for the delivered native LIVE implementation.
{
  const looper = read('looper.js');
  const droneCard = looper.slice(looper.indexOf('        function createLiveDroneCard('), looper.indexOf('        function syncLiveDroneCards('));
  const samplerCard = looper.slice(looper.indexOf('        function createLiveSamplerCard('), looper.indexOf('        function syncLiveSamplerCards('));
  const liveHelpers = looper.slice(looper.indexOf('        function liveDroneId('), looper.indexOf('        function refresh() {'));
  assert(droneCard.includes('droneUi.togglePlay(id)'), 'LIVE drone card uses the shared native drone transport adapter');
  assert(droneCard.includes('droneUi.handlePresetSelect(id,event.target)'), 'LIVE drone preset recall uses the shared model-aware preset owner');
  assert(droneCard.includes('controlsHost:root.querySelector(\'[data-live-drone-controls]\')'), 'LIVE drone card binds the compact controls host');
  assert(droneCard.includes("event.target?.closest?.('input,select,button,textarea,a,label,canvas')"), 'LIVE drone header ignores nested controls');
  assert(samplerCard.includes('samplerUi.togglePlay(id)'), 'LIVE sampler card uses the shared native sampler request path');
  assert(!samplerCard.includes('keydown'), 'LIVE sampler card invents no keyboard behavior');
  assert(!samplerCard.includes('reverse') && !samplerCard.includes('normalize'), 'LIVE sampler card invents no unsupported sampler FX');
  assert(liveHelpers.includes('droneUi.renderLinks(d,entry.root)'), 'LIVE drones share the common colored chain links');
  assert(liveHelpers.includes('samplerUi.setVolume(id,value)'), 'LIVE sampler strip shares the sampler volume owner');
  assert(liveHelpers.includes('samplerUi.toggleMute(id)'), 'LIVE sampler strip shares sampler mute');
  assert(liveHelpers.includes('samplerUi.toggleSolo(id)'), 'LIVE sampler strip shares sampler solo');
  assert(liveHelpers.includes('droneUi.toggleSolo(id)'), 'LIVE drone strip shares native drone solo');
  assert(!liveHelpers.includes('Drone solo is not available in the native build'), 'drone solo is no longer advertised unavailable');
  assert(liveHelpers.includes('Drone output metering is not available in the native build'), 'drone metering is truthfully unavailable');
  assert(liveHelpers.includes('Sampler output metering is not available in the native build'), 'sampler metering is truthfully unavailable');
  assert(!/new AudioContext|createOscillator|createGainNode|analyser/.test(liveHelpers), 'LIVE adapters create no browser audio engine');
  assert(looper.includes('syncLiveMixerInventory(snapshot);'), 'refresh reconciles expanded native inventories');
  assert(looper.includes('syncLiveDroneCards(snapshot);') && looper.includes('syncLiveSamplerCards(snapshot);'), 'snapshot refresh reconciles stable LIVE cards');
  assert(looper.includes('window.AionLivePanelState(snapshot);'), 'LIVE panel presentation keeps the original updater path');
}

console.log('PASS: native LIVE drone/sampler inventory, markup, panel priority, shared adapter ownership, unavailable-field truthfulness and stable navigation source invariants (static/source scope; runtime UI, audio and Linux checks are separate)');
