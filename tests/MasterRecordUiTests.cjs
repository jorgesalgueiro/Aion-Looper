// Focused Master Rec UI repair regression: reuse the original project/menu
// controls and remove the injected VU recording button/paragraphs.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const root = path.resolve(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'resources/native/looper.js'), 'utf8');
const html = fs.readFileSync(path.join(root, 'resources/ui/index.html'), 'utf8');
const reference = fs.readFileSync(path.join(root, '.reference/Ascii-Looper/index.html'), 'utf8');

// The pinned reference content stays identical; the original project/menu
// button and timer remain at their original location with original labels.
// A Git checkout may convert line endings (the product copy keeps CRLF on
// Windows while a Linux checkout of the reference is LF), so compare the text
// after normalizing line endings only. Any real content edit still differs.
const normalizeEol = value => value.replace(/\r\n/g, '\n');
const sameReference = (actual, expected) => normalizeEol(actual) === normalizeEol(expected);
assert(sameReference(html, reference), 'reference index.html content remains untouched');
assert(sameReference(normalizeEol(reference).replace(/\n/g, '\r\n'), reference), 'CRLF/LF checkout encoding alone is accepted');
assert(!sameReference(reference.replace('<title>', '<title> '), reference), 'a real reference HTML edit is still rejected');
const captureStart = html.indexOf('<section class="project-menu-section project-capture-section"');
const captureEnd = html.indexOf('</section>', captureStart);
assert(captureStart >= 0 && captureEnd > captureStart, 'original CAPTURE & EXPORT project/menu section exists');
const capture = html.slice(captureStart, captureEnd);
assert(capture.includes('<button onclick="toggleMasterRecording()" id="masterRecBtn" class="std-btn btn-red project-master-record" data-i18n="MASTER_REC" data-i18n-title="TIP_MASTER_REC">[M]ASTER REC</button>'), 'original [M]ASTER REC button keeps its ID/classes/label');
assert(capture.includes('<div id="masterRecTimeDisplay" class="project-record-time">00:00</div>'), 'original timer keeps its ID/class/initial label');
const masterStart = html.indexOf('<div class="retro-module" id="mod-master"');
const masterEnd = html.indexOf('<div class="main-tabs">', masterStart);
const masterMarkup = html.slice(masterStart, masterEnd);
assert(!masterMarkup.includes('masterRecBtn') && !masterMarkup.includes('masterRecTimeDisplay') && !masterMarkup.includes('native-record-master'),
  'project/menu recording controls are not duplicated in MASTER OUTPUT/VU');

// The native controller no longer creates the duplicate MASTER OUTPUT/VU button,
// status paragraph or pre-limiter REC paragraph, and reuses the original controls.
for (const forbidden of ['native-record-master', 'native-record-master-status', 'native-rec-meter', 'masterRecordButton', 'masterRecordStatusLine', 'recordMeterLine']) {
  assert(!source.includes(forbidden), 'duplicate recording UI/identifier removed: ' + forbidden);
}
assert(source.includes("const masterRecBtn=document.getElementById('masterRecBtn');"), 'reuses original masterRecBtn');
assert(source.includes("const masterRecTimeDisplay=document.getElementById('masterRecTimeDisplay');"), 'reuses original masterRecTimeDisplay');
const outputStart = source.indexOf('const output = document.createElement');
const outputEnd = source.indexOf('const masterHeader=', outputStart);
assert(outputStart >= 0 && outputEnd > outputStart, 'locate master volume injection block');
const outputBlock = source.slice(outputStart, outputEnd);
assert(outputBlock.includes("document.querySelector('#mod-master .module-content').append(output);"), 'only original master volume row is appended to VU area');
assert(!outputBlock.includes('createElement(\'button\')') && !outputBlock.includes('createElement(\'p\')') && !outputBlock.includes('insertAdjacentElement'), 'no duplicate controls/paragraphs injected into MASTER OUTPUT/VU');
assert(source.includes('if(masterRecBtn)masterRecBtn.addEventListener(\'click\',toggleMasterRecord);'), 'original button is wired to native start/stop handler');
const enableStart = source.indexOf('const enable = element =>');
const enableEnd = source.indexOf('].forEach(enable);', enableStart);
const enableList = source.slice(source.lastIndexOf('[', enableEnd) + 1, enableEnd).split(',').map(name => name.trim());
assert(enableList.includes('masterRecBtn'), 'original masterRecBtn participates in the existing host enable path');

// Production click handler: idle start requests immediate local take storage
// without any chooser, active take stops, choosing/saving are ignored, and
// rejection/transport errors surface via notify().
const handlerStart = source.indexOf('        const toggleMasterRecord=async()=>{');
const handlerEnd = source.indexOf('        if(masterRecBtn)masterRecBtn.addEventListener', handlerStart);
assert(handlerStart >= 0 && handlerEnd > handlerStart, 'locate production master record click handler');
const handlerBody = source.slice(handlerStart, handlerEnd) + '\nthis.toggleMasterRecord=toggleMasterRecord;';
(async () => {
  {
    const calls = [], errors = [];
    let snap = { generation: 7, masterRecordState: 'idle' };
    let reply = { ok: true };
    const context = { error: '', enabled: () => true, get snapshot() { return snap; }, rpc: async request => { calls.push(request); return reply; }, notify: message => errors.push(message), refresh: () => { ++context.refreshes; }, refreshes: 0 };
    vm.createContext(context);
    vm.runInContext(handlerBody, context);
    await context.toggleMasterRecord();
    assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))), { operation: 'masterRecord', action: 'start', local: true, generation: 7 }, 'idle click starts immediately in local take storage with generation and no chooser');
    assert(!Object.prototype.hasOwnProperty.call(calls.at(-1), 'choose'), 'idle click never requests a destination picker before capture');
    snap = { generation: 7, masterRecordState: 'recording' };
    await context.toggleMasterRecord();
    assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))), { operation: 'masterRecord', action: 'stop' }, 'active take click requests stop');
    for (const state of ['starting', 'stopping']) {
      snap = { generation: 7, masterRecordState: state };
      await context.toggleMasterRecord();
      assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))), { operation: 'masterRecord', action: 'stop' }, state + ' remains an active stop gesture');
    }
    const count = calls.length;
    snap = { generation: 7, masterRecordState: 'choosing' };
    await context.toggleMasterRecord();
    assert.equal(calls.length, count, 'choosing state cannot dispatch a duplicate request');
    snap = { generation: 7, masterRecordState: 'saved', masterRecordSaveBusy: true };
    await context.toggleMasterRecord();
    assert.equal(calls.length, count, 'explicit save/export blocks a concurrent record gesture');
    snap = { generation: 7, masterRecordState: 'failed' };
    await context.toggleMasterRecord();
    assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))), { operation: 'masterRecord', action: 'start', local: true, generation: 7 }, 'failed local take can be retried immediately into new local storage');
    assert.equal(context.error, '', 'successful requests clear prior error');
    snap = { generation: 9, masterRecordState: 'idle' };
    reply = { ok: false, error: 'Local take storage unavailable' };
    await context.toggleMasterRecord();
    assert.equal(errors.at(-1), 'Local take storage unavailable', 'native rejection is surfaced');
    reply = null;
    context.rpc = async () => { throw Error('transport closed'); };
    await context.toggleMasterRecord();
    assert.equal(errors.at(-1), 'transport closed', 'transport error is surfaced');
    context.error = 'old';
    context.enabled = () => false;
    const disabledCount = calls.length;
    await context.toggleMasterRecord();
    assert.equal(calls.length, disabledCount, 'disabled audio ignores click');
    assert.equal(context.error, 'old', 'disabled click does not clear error');
    assert(context.refreshes >= 6, 'each handled click refreshes native UI state');
  }

  // Production refresh block: original label is preserved; state/chooser/title
  // and MM:SS elapsed timing update on the original button/timer.
  const blockStart = source.indexOf('            {\n                const state=snapshot.masterRecordState');
  const blockEnd = source.indexOf('            const metroOn=', blockStart);
  assert(blockStart >= 0 && blockEnd > blockStart, 'locate production master record state update block');
  const block = source.slice(blockStart, blockEnd);
  const makeButton = (textContent='[M]ASTER REC') => ({ disabled: false, textContent, title: '', attrs: {}, setAttribute(name, value) { this.attrs[name] = String(value); } });
  const makeDisplay = () => ({ textContent: '00:00' });
  const render = (active, snapshot) => {
    const masterRecBtn = makeButton(), masterRecTimeDisplay = makeDisplay();
    const exportMasterBtn = makeButton('EXP MASTER'), exportInputBtn = makeButton('EXP INPUT'), exportAllBtn = makeButton('[E]XP ALL');
    const context = { active, snapshot, masterRecBtn, masterRecTimeDisplay, exportMasterBtn, exportInputBtn, exportAllBtn };
    vm.createContext(context);
    vm.runInContext(block, context);
    return { masterRecBtn, masterRecTimeDisplay, exportMasterBtn, exportInputBtn, exportAllBtn };
  };
  let ui = render(true, { masterRecordState: 'idle', masterRecordSeconds: 0 });
  assert.equal(ui.masterRecBtn.disabled, false);
  assert.equal(ui.masterRecBtn.attrs['aria-pressed'], 'false');
  assert.equal(ui.masterRecBtn.textContent, '[M]ASTER REC', 'original label stays unchanged');
  assert(ui.masterRecBtn.title.includes('Record the performed input+loop mix'), 'idle title describes native recording');
  assert.equal(ui.masterRecTimeDisplay.textContent, '00:00');
  ui = render(true, { masterRecordState: 'recording', masterRecordSeconds: 125.9 });
  assert.equal(ui.masterRecBtn.disabled, false);
  assert.equal(ui.masterRecBtn.attrs['aria-pressed'], 'true');
  assert.equal(ui.masterRecBtn.textContent, '[M]ASTER REC', 'recording keeps original label');
  assert(ui.masterRecBtn.title.includes('Stop and finalize'), 'recording title describes stop');
  assert.equal(ui.masterRecTimeDisplay.textContent, '02:05', 'elapsed seconds render as MM:SS on original timer');
  ui = render(true, { masterRecordState: 'choosing', masterRecordSeconds: 0 });
  assert.equal(ui.masterRecBtn.disabled, true, 'open native chooser disables original button');
  assert(ui.masterRecBtn.title.includes('Choose a master recording destination'), 'chooser state is exposed');
  ui = render(false, { masterRecordState: 'idle', masterRecordSeconds: 0 });
  assert.equal(ui.masterRecBtn.disabled, true, 'inactive audio disables original button');
  // Status/error line remains the existing native-status element without adding controls.
  assert(source.includes('if(snapshot.masterRecordStatus)status.textContent+=` | ${snapshot.masterRecordStatus}`;'), 'native record status remains in existing status line');
  assert(source.includes('const notify = message => {error=String(message); status.textContent=error;};'), 'native errors remain on existing status line');
  assert(source.includes('inputCaptureIndicator') && source.includes('inputCaptureWarning'), 'retained recording capture indicators stay present');
  assert(source.includes('releasePointer') && source.includes('lostpointercapture'), 'pointer cancellation fixes stay present');
  assert(source.includes("operation:'masterRecord',action:'start',local:true,generation:snapshot.generation"), 'native immediate local-take start protocol retained');
  assert(!source.includes("action:'start',choose:true"), 'no pre-capture destination chooser request remains in the shared controller');
  assert(source.includes("operation:'masterRecord',action:'save',choose:true"), 'existing export controls route to the shared completed-take save chooser');
  for (const name of ['exportMasterBtn', 'exportInputBtn', 'exportAllBtn'])
    assert(source.includes(name) && source.includes(`for(const exportButton of [exportMasterBtn,exportInputBtn,exportAllBtn])`), 'existing export controls are wired without redesign: '+name);
  ui = render(true, { masterRecordState: 'saved', masterRecordSeconds: 42.5, masterRecordSaveBusy: true });
  assert.equal(ui.masterRecBtn.disabled, true, 'explicit save/export disables the record button until settled');
  assert(ui.masterRecBtn.title.includes('Saving the completed master take'), 'save/export in progress is exposed');
  assert.equal(ui.exportMasterBtn.disabled, true, 'save busy disables master export');
  assert.equal(ui.exportInputBtn.disabled, true, 'save busy disables input stem export');
  assert.equal(ui.exportAllBtn.disabled, true, 'save busy disables all-stem export');
  ui = render(true, { masterRecordState: 'recording', masterRecordSeconds: 3 });
  assert.equal(ui.exportMasterBtn.disabled, true, 'active take disables export controls');
  ui = render(true, { masterRecordState: 'saved', masterRecordSeconds: 42.5, masterRecordLocal: true, masterRecordLocalFinalized: false });
  assert.equal(ui.exportMasterBtn.disabled, true, 'unfinalized local take disables export controls');
  ui = render(true, { masterRecordState: 'saved', masterRecordSeconds: 42.5, masterRecordExportPath: 'C:/x.wav' });
  assert.equal(ui.masterRecBtn.disabled, false, 'completed local take can start a repeated take');
  assert.equal(ui.masterRecBtn.attrs['aria-pressed'], 'false', 'completed local take is no longer pressed');
  assert.equal(ui.masterRecTimeDisplay.textContent, '00:42', 'completed local take keeps its captured duration');
  ui = render(true, { masterRecordState: 'saved', masterRecordSeconds: 42.5, masterRecordLocal: true, masterRecordLocalFinalized: true });
  assert.equal(ui.exportMasterBtn.disabled, false, 'completed local take enables EXP MASTER');
  assert.equal(ui.exportInputBtn.disabled, false, 'completed local take enables EXP INPUT stems');
  assert.equal(ui.exportAllBtn.disabled, false, 'completed local take enables EXP ALL stems');
  assert(ui.exportMasterBtn.title.includes('aligned input/loop/drone/sampler'), 'export title describes complete take stem set');

  // Existing EXP MASTER / EXP INPUT / EXP ALL controls save the completed
  // local take through the shared native chooser save transaction.
  const exportHandlerStart = source.indexOf('        const exportMasterTake=async()=>{');
  const exportHandlerEnd = source.indexOf('        for(const exportButton of [exportMasterBtn,exportInputBtn,exportAllBtn])', exportHandlerStart);
  assert(exportHandlerStart >= 0 && exportHandlerEnd > exportHandlerStart, 'locate production export handler');
  const exportBody = source.slice(exportHandlerStart, exportHandlerEnd) + '\nthis.exportMasterTake=exportMasterTake;';
  {
    const calls = [], errors = [];
    let snap = { masterRecordState: 'saved', masterRecordLocal: true, masterRecordLocalFinalized: true };
    let reply = { ok: true };
    const context = { error: '', enabled: () => true, get snapshot() { return snap; }, rpc: async request => { calls.push(request); return reply; }, notify: message => errors.push(message), refresh: () => { ++context.refreshes; }, refreshes: 0 };
    vm.createContext(context);
    vm.runInContext(exportBody, context);
    await context.exportMasterTake();
    assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))), { operation: 'masterRecord', action: 'save', choose: true }, 'export control opens the shared save chooser for the completed local take');
    const count = calls.length;
    snap = { masterRecordState: 'recording' };
    await context.exportMasterTake();
    assert.equal(calls.length, count, 'active take blocks export');
    assert(errors.at(-1).includes('No completed local RECORD MASTER take'), 'unavailable export reports no completed local take');
    snap = { masterRecordState: 'saved', masterRecordLocal: true, masterRecordLocalFinalized: true, masterRecordSaveBusy: true };
    await context.exportMasterTake();
    assert.equal(calls.length, count, 'save busy blocks duplicate export');
    snap = { masterRecordState: 'saved', masterRecordLocal: true, masterRecordLocalFinalized: true };
    reply = { ok: false, error: 'RECORD MASTER save unavailable' };
    await context.exportMasterTake();
    assert.equal(errors.at(-1), 'RECORD MASTER save unavailable', 'export rejection is surfaced');
  }

  // Reference KeyM parity: one global master-record toggle per press, with the
  // original text-entry/modifier guards and no loop ownership while a loop
  // gesture is selected/held. Repeats are ignored like the native KeyN port.
  {
    const controls = fs.readFileSync(path.join(root, 'resources/native/controls.js'), 'utf8');
    assert(source.includes('masterRecord:toggleMasterRecord'), 'looper routes KeyM to the existing master-record handler');
    assert(controls.includes("event.code==='KeyM'&&!this.presses.size"), 'native dispatcher keeps the reference global fallback and loop-gesture guard');
    const context = { window: {} };
    vm.runInNewContext(controls, context);
    const Performance = context.window.AionPerformance;
    const timers = new Map();
    let timer = 0, records = 0, loopActions = 0, prevented = 0;
    const keyboard = new Performance({
      track: () => ({ state: 'empty' }),
      action: () => { ++loopActions; },
      hold: () => { ++loopActions; },
      masterRecord: () => { ++records; }
    }, { set: fn => { timers.set(++timer, fn); return timer; }, clear: id => timers.delete(id) });
    const key = (extra = {}) => ({ code: 'KeyM', key: 'm', target: { tagName: 'BODY' }, preventDefault: () => { ++prevented; }, ...extra });
    keyboard.down(key());
    assert.equal(records, 1, 'one M press dispatches one master-record toggle');
    assert.equal(prevented, 1, 'M consumes its keyboard event');
    assert.equal(loopActions, 0, 'M never selects or acts on a loop');
    assert.equal(keyboard.presses.size, 0, 'M creates no held loop press');
    assert.equal(timers.size, 0, 'M creates no hold/delete timers');
    keyboard.down(key());
    assert.equal(records, 2, 'a second press dispatches exactly one more toggle');
    for (const extra of [{ repeat: true }, { ctrlKey: true }, { metaKey: true }, { altKey: true }]) {
      const before = records;
      keyboard.down(key(extra));
      assert.equal(records, before, 'M repeat/modifier is ignored: ' + JSON.stringify(extra));
    }
    for (const target of [{ tagName: 'INPUT', type: 'text' }, { tagName: 'TEXTAREA' }, { tagName: 'SELECT' }, { tagName: 'DIV', isContentEditable: true }]) {
      const before = records;
      keyboard.down(key({ target }));
      assert.equal(records, before, 'M never dispatches while typing: ' + JSON.stringify(target));
    }
    keyboard.press(0, 'Digit1');
    const held = records;
    keyboard.down(key());
    assert.equal(records, held, 'M is ignored while a loop gesture is selected');
    keyboard.release('Digit1');
    keyboard.down(key());
    assert.equal(records, held + 1, 'M resumes after the loop gesture releases');
    keyboard.cancel();
  }
  console.log('PASS: Master Rec reuses original project/menu [M]ASTER REC button and timer, removes VU duplicates, preserves native start/stop/chooser/state/timing/errors, KeyM parity/guards and retained indicators');
})().catch(error => { console.error(error); process.exitCode = 1; });
