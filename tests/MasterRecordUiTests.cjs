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

// The pinned reference assets stay byte-identical; the original project/menu
// button and timer remain at their original location with original labels.
assert.equal(Buffer.compare(fs.readFileSync(path.join(root, 'resources/ui/index.html')),
  fs.readFileSync(path.join(root, '.reference/Ascii-Looper/index.html'))), 0,
  'reference index.html remains untouched');
assert.equal(html, reference);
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
assert(source.includes('if(masterRecBtn)masterRecBtn.addEventListener(\'click\',toggleMasterRecord);'), 'original button is wired to native start/stop/chooser handler');
const enableStart = source.indexOf('const enable = element =>');
const enableEnd = source.indexOf('].forEach(enable);', enableStart);
const enableList = source.slice(source.lastIndexOf('[', enableEnd) + 1, enableEnd).split(',').map(name => name.trim());
assert(enableList.includes('masterRecBtn'), 'original masterRecBtn participates in the existing host enable path');

// Production click handler: idle start includes choose+generation, active take
// stops, choosing is ignored, rejection/transport errors surface via notify().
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
    assert.deepEqual(JSON.parse(JSON.stringify(calls.at(-1))), { operation: 'masterRecord', action: 'start', choose: true, generation: 7 }, 'idle click requests native chooser/start with generation');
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
    assert.equal(calls.length, count, 'choosing state cannot dispatch a duplicate chooser request');
    assert.equal(context.error, '', 'successful requests clear prior error');
    snap = { generation: 9, masterRecordState: 'idle' };
    reply = { ok: false, error: 'Destination dialog unavailable' };
    await context.toggleMasterRecord();
    assert.equal(errors.at(-1), 'Destination dialog unavailable', 'native rejection is surfaced');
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
    assert(context.refreshes >= 5, 'each handled click refreshes native UI state');
  }

  // Production refresh block: original label is preserved; state/chooser/title
  // and MM:SS elapsed timing update on the original button/timer.
  const blockStart = source.indexOf('            {\n                const state=snapshot.masterRecordState');
  const blockEnd = source.indexOf('            const metroOn=', blockStart);
  assert(blockStart >= 0 && blockEnd > blockStart, 'locate production master record state update block');
  const block = source.slice(blockStart, blockEnd);
  const makeButton = () => ({ disabled: false, textContent: '[M]ASTER REC', title: '', attrs: {}, setAttribute(name, value) { this.attrs[name] = String(value); } });
  const makeDisplay = () => ({ textContent: '00:00' });
  const render = (active, snapshot) => {
    const masterRecBtn = makeButton(), masterRecTimeDisplay = makeDisplay();
    const context = { active, snapshot, masterRecBtn, masterRecTimeDisplay };
    vm.createContext(context);
    vm.runInContext(block, context);
    return { masterRecBtn, masterRecTimeDisplay };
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
  assert(source.includes("operation:'masterRecord',action:'start',choose:true,generation:snapshot.generation"), 'native chooser/start protocol retained');
  console.log('PASS: Master Rec reuses original project/menu [M]ASTER REC button and timer, removes VU duplicates, preserves native start/stop/chooser/state/timing/errors and retained indicators');
})().catch(error => { console.error(error); process.exitCode = 1; });
