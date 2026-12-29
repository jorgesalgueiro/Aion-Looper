"""External CLI controls the actual running production processor."""
import json
from pathlib import Path
import subprocess
import sys
import time
root, instance = sys.argv[1:3]
export_dir = Path(sys.argv[3]) if len(sys.argv) > 3 else None
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'
def cli(*args):
    result = subprocess.run([sys.executable, str(client), '--root', root, '--instance', instance, *args], capture_output=True, text=True, timeout=8)
    assert result.returncode == 0, (args, result.stdout, result.stderr)
    return json.loads(result.stdout)
assert cli('dusk', '20', 'preset', '--preset', 'ghost-choir')['applied']
assert cli('dusk', '20', 'on')['applied']
assert cli('dusk', '20', 'get')['dusk']['values']['haunt'] == 413
assert cli('dusk', '20', 'set', '--parameter', 'grainMix', '--value', '0.12345678901234566')['applied']
assert cli('dusk', '20', 'get')['dusk']['values']['grainMix'] == .12345678901234566
assert cli('dusk', '20', 'reset')['applied']
assert cli('dusk', '20', 'get')['dusk']['enabled']
assert cli('dusk', '20', 'toggle')['applied']
assert not cli('dusk', '20', 'get')['dusk']['enabled']
if cli('status').get('audioReady'):
    assert cli('drone', 'solo', '0')['droneSoloId'] == 0
    assert cli('drone', 'get', '0')['drone']['solo'] is True
    assert cli('drone', 'solo', '0')['droneSoloId'] == -1
    freeze = cli('drone', 'freeze', 'status', '0')
    assert freeze['ok'] and freeze['freeze']['active'] is False, freeze
    assert 'droneFreezeStatus' in freeze, freeze
if export_dir is not None:
    reply = cli('drone', 'export', '0', 'CliDrone.wav')
    assert reply['ok'], reply
    status = None
    for _ in range(500):
        status = cli('status')
        if not status.get('exportBusy'):
            break
        time.sleep(.02)
    else:
        raise AssertionError(('CLI drone export did not settle', status))
    assert status.get('exportStatus') == 'WAV saved', status
    wet = export_dir / 'CliDrone.wav'
    dry = export_dir / 'CliDrone.dry.wav'
    assert Path(status.get('exportWetPath', '')).resolve() == wet.resolve(), status
    assert Path(status.get('exportDryPath', '')).resolve() == dry.resolve(), status
    for file in (wet, dry):
        data = file.read_bytes()
        assert data[:4] == b'RIFF' and data[8:12] == b'WAVE' and len(data) > 44, data[:44]
        assert any(data[44:]), file
    print('PASS external drone export CLI: shared native request/chooser/status produced exact wet+dry sibling files')
print('PASS external Dusk CLI: preset/on/set/get/reset/toggle, exact receipts and precision')
