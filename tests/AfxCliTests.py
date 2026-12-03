"""External CLI drives the same native AFX registry operation as the GUI.

The document text travels through the ordinary `request` operation, so the CLI
and the in-process request path share one owner, one validation and one DSP.
"""
import json
import subprocess
import sys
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
# Refusals travel through the same operation: no partial publication.
refused = cli('request', json.dumps({"operation": "afx", "action": "import",
                                     "document": json.dumps(dict(document, processorName="Wrong")),
                                     "letter": "J", "generation": generation}), allow_failure=True)
assert not refused.get('ok') and refused.get('afxStatus') == 'unsupported', refused
assert cli('status')['afxCount'] == 2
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
print('PASS external AFX CLI: shared import, refusal, routing, scheduled edit')
