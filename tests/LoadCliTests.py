"""External development CLI, actual production PCM24 WAV load admission/receipt."""
import json
from pathlib import Path
import subprocess
import sys
import time

root, instance, wav_path = sys.argv[1:4]
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'


def cli(*args, code=0):
    process = subprocess.run(
        [sys.executable, str(client), '--root', root, '--instance', instance, *args],
        capture_output=True, text=True, timeout=8)
    assert process.returncode == code, (args, process.stdout, process.stderr)
    return json.loads(process.stdout)


reply = cli('load', '4', wav_path)
assert reply['ok'] and reply['queued'] and reply['requestId'] > 0, reply
for _ in range(200):
    status = cli('status')
    track = status['tracks'][3]
    if not status['loadBusy'] and track['state'] == 'stopped':
        break
    time.sleep(.02)
else:
    raise AssertionError(('WAV load did not settle', status))
assert track['length'] == 8, track
assert track['sourceChannels'] == 2, track
assert track['startDelay'] == 0, track
assert track['name'] == 'rate441', track
assert status['loadRequest'] == reply['requestId'], status
assert status['loadStatus'].startswith('Loaded WAV'), status
print('PASS external PCM24 WAV CLI: exact admission receipt, settled stopped/start0 stereo target and native status')
