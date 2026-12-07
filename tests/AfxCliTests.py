"""External CLI drives the same native AFX registry operation as the GUI.

The document path goes through the same parse/resolve/prepare/admit/receipt
owner as the raw document request and the native picker; the CLI reports success
only after this exact request's audio acknowledgement.
"""
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

root, instance = sys.argv[1:3]
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'


def cli(*args, allow_failure=False):
    result = subprocess.run([sys.executable, str(client), '--root', root, '--instance', instance, *args],
                            capture_output=True, text=True, timeout=8)
    if not allow_failure:
        assert result.returncode == 0, (args, result.stdout, result.stderr)
    return json.loads(result.stdout)


status = cli('status')
assert status['ok'], status
generation = status['generation']
assert status['afxCount'] == 1, status
assert status['afx'][0]['id'] == 'Gain' and status['afx'][0]['letter'] == 'E', status['afx']
assert status['afx'][0]['backend'] == 'aion.afx.stereo-gain.v1'
document = {
    "name": "CliGain",
    "code": "I",
    "nativeBackend": "aion.afx.stereo-gain.v1",
    "processorName": "AfxStereoGainProcessor",
    "parameters": [
        {"name": "gain", "defaultValue": 0.25, "min": 0, "max": 2},
        {"name": "pan", "defaultValue": 0.5, "min": -1, "max": 1},
    ],
}
reply = cli('request', json.dumps({"operation": "afx", "action": "import",
                                   "document": json.dumps(document), "letter": "I",
                                   "generation": generation}))
assert reply.get('ok') and reply.get('afxStatus') == 'queued', reply
deadline = time.monotonic() + 6
while time.monotonic() < deadline:
    status = cli('status')
    if status.get('afxCount') == 2:
        break
    time.sleep(0.05)
assert status['afxCount'] == 2, status
assert any(effect['id'] == 'CliGain' and effect['letter'] == 'I' for effect in status['afx']), status['afx']
# The file route uses the same owner. The CLI sends only the path; the native
# message thread reads, size/UTF-8 validates and parses it off audio.
with tempfile.TemporaryDirectory() as temporary:
    path = Path(temporary) / 'cli-file.afx'
    path.write_text(json.dumps({
        "name": "CliFile",
        "code": "J",
        "nativeBackend": "aion.afx.stereo-gain.v1",
        "processorName": "AfxStereoGainProcessor",
        "color": "#12ab34",
        "parameters": [
            {"name": "gain", "label": "File Gain", "defaultValue": 0.3, "min": 0, "max": 2, "step": 0.05},
            {"name": "pan", "defaultValue": -0.2, "min": -1, "max": 1},
        ],
    }), encoding='utf-8')
    imported = cli('afx', 'import', str(path))
    assert imported.get('ok') and imported.get('applied') and imported.get('status') == 'ready', imported
    status = cli('status')
    file_effect = next(effect for effect in status['afx'] if effect['id'] == 'CliFile')
    assert file_effect['letter'] == 'J' and file_effect['color'] == '#12ab34', file_effect
    assert file_effect['parameters']['gain']['label'] == 'File Gain', file_effect
    # The GUI/file route starts disabled unless asked otherwise; this raw CLI
    # route keeps the historical enabled default.
    assert file_effect['tracks'][0]['enabled'] and file_effect['tracks'][19]['enabled'], file_effect
    # A missing file is refused without touching the previous registry.
    missing = cli('afx', 'import', str(Path(temporary) / 'absent.afx'), allow_failure=True)
    assert not missing.get('ok') and missing.get('error') == 'file_not_found', missing
    assert cli('status')['afxCount'] == 3
# Refusals travel through the same operation: no partial publication.
refused = cli('request', json.dumps({"operation": "afx", "action": "import",
                                     "document": json.dumps(dict(document, processorName="Wrong")),
                                     "letter": "L", "generation": generation}), allow_failure=True)
assert not refused.get('ok') and refused.get('afxStatus') == 'unsupported', refused
assert cli('status')['afxCount'] == 3
# The file-defined letter routes through the ordinary chain command.
assert cli('chain', '20', 'set', 'IQ')['applied']
assert cli('chain', '20', 'get')['signalChain'] == 'IQ'
# The published snapshot follows the audio acknowledgement, not admission.
deadline = time.monotonic() + 6
while time.monotonic() < deadline:
    status = cli('status')
    if status['tracks'][19]['signalChain'] == 'IQ':
        break
    time.sleep(0.05)
assert status['tracks'][19]['signalChain'] == 'IQ', (
    status['tracks'][19]['signalChain'], status['tracks'][19]['clearEpoch'], status['afxCount'],
    status['afxLetterMask'], status['afxLastStatus'])
# A scheduled value edit travels through the same operation with a sample offset.
edit = cli('request', json.dumps({"operation": "afx", "action": "set", "id": "Gain",
                                  "values": {"gain": 0.8, "pan": 0.0}, "offset": 0,
                                  "generation": generation}))
assert edit.get('ok') and edit.get('afxStatus') == 'queued', edit
assert isinstance(edit.get('frame'), int), edit
deadline = time.monotonic() + 6
while time.monotonic() < deadline:
    status = cli('status')
    if abs(status['afx'][0]['values']['gain'] - 0.8) < 1e-6:
        break
    time.sleep(0.05)
assert abs(status['afx'][0]['values']['gain'] - 0.8) < 1e-6, status['afx']
assert not status['afxPendingValue'], status
# The legacy unscoped edit wrote every track; a track-scoped CLI edit must write
# only its exact target and leave the other loop's values and enable state alone.
scoped = cli('afx', 'set', '--id', 'Gain', '--track', '20', '--gain', '1.1', '--pan', '0.4', '--off')
assert scoped.get('ok') and scoped.get('applied'), scoped
status = cli('status')
gain = next(effect for effect in status['afx'] if effect['id'] == 'Gain')
assert abs(gain['tracks'][19]['values']['gain'] - 1.1) < 1e-6, gain['tracks'][19]
assert abs(gain['tracks'][19]['values']['pan'] - 0.4) < 1e-6, gain['tracks'][19]
assert gain['tracks'][19]['enabled'] is False, gain['tracks'][19]
assert abs(gain['tracks'][0]['values']['gain'] - 0.8) < 1e-6, gain['tracks'][0]
assert gain['tracks'][0]['enabled'] is True, gain['tracks'][0]
# A track-scoped edit through the raw operation also targets one loop only.
raw_scoped = cli('request', json.dumps({"operation": "afx", "action": "set", "id": "Gain",
                                        "track": 0, "values": {"gain": 0.6, "pan": 0.0},
                                        "generation": generation}))
assert raw_scoped.get('ok') and raw_scoped.get('afxStatus') == 'queued', raw_scoped
deadline = time.monotonic() + 6
while time.monotonic() < deadline:
    status = cli('status')
    gain = next(effect for effect in status['afx'] if effect['id'] == 'Gain')
    if abs(gain['tracks'][0]['values']['gain'] - 0.6) < 1e-6:
        break
    time.sleep(0.05)
assert abs(gain['tracks'][0]['values']['gain'] - 0.6) < 1e-6, gain['tracks'][0]
assert abs(gain['tracks'][19]['values']['gain'] - 1.1) < 1e-6, gain['tracks'][19]
# The second compiled backend travels through the same CLI import/set path. Its
# canonical cutoff/resonance descriptors, not gain/pan, are the controls.
with tempfile.TemporaryDirectory() as temporary:
    path = Path(temporary) / 'cli-lowpass.afx'
    path.write_text(json.dumps({
        "name": "CliLowpass",
        "code": "X",
        "nativeBackend": "aion.afx.stereo-lowpass.v1",
        "processorName": "AfxStereoLowpassProcessor",
        "parameters": [
            {"name": "cutoff", "defaultValue": 1200, "min": 20, "max": 12000, "step": 1},
            {"name": "resonance", "defaultValue": 0.8, "min": 0.6, "max": 2.0, "step": 0.01},
        ],
    }), encoding='utf-8')
    imported = cli('afx', 'import', str(path))
    assert imported.get('ok') and imported.get('applied') and imported.get('status') == 'ready', imported
    status = cli('status')
    lowpass = next(effect for effect in status['afx'] if effect['id'] == 'CliLowpass')
    assert lowpass['letter'] == 'X', lowpass
    assert lowpass['backend'] == 'aion.afx.stereo-lowpass.v1', lowpass
    assert lowpass['processor'] == 'AfxStereoLowpassProcessor', lowpass
    assert sorted(lowpass['parameters'].keys()) == ['cutoff', 'resonance'], lowpass['parameters']
    assert abs(lowpass['tracks'][0]['values']['cutoff'] - 1200) < 1e-6, lowpass['tracks'][0]
    assert abs(lowpass['tracks'][0]['values']['resonance'] - 0.8) < 1e-6, lowpass['tracks'][0]
    edited = cli('afx', 'set', '--id', 'CliLowpass', '--track', '20',
                 '--cutoff', '2200', '--resonance', '1.3')
    assert edited.get('ok') and edited.get('applied'), edited
    status = cli('status')
    lowpass = next(effect for effect in status['afx'] if effect['id'] == 'CliLowpass')
    assert abs(lowpass['tracks'][19]['values']['cutoff'] - 2200) < 1e-6, lowpass['tracks'][19]
    assert abs(lowpass['tracks'][19]['values']['resonance'] - 1.3) < 1e-6, lowpass['tracks'][19]
    assert abs(lowpass['tracks'][0]['values']['cutoff'] - 1200) < 1e-6, lowpass['tracks'][0]
print('PASS external AFX CLI: file import, refusal, routing, broadcast and per-track edits')
