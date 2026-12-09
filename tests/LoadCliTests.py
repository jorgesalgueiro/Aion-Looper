"""External development CLI, actual production PCM24 and float32 WAV load admission."""
import json
from pathlib import Path
import subprocess
import sys
import time

root, instance, wav_path, float_path = sys.argv[1:5]
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'


def cli(*args, code=0):
    process = subprocess.run(
        [sys.executable, str(client), '--root', root, '--instance', instance, *args],
        capture_output=True, text=True, timeout=8)
    assert process.returncode == code, (args, process.stdout, process.stderr)
    return json.loads(process.stdout)


def load_and_wait(track_number, track_index, wav, name, length):
    reply = cli('load', track_number, wav)
    assert reply['ok'] and reply['queued'] and reply['requestId'] > 0, reply
    for _ in range(200):
        status = cli('status')
        track = status['tracks'][track_index]
        if not status['loadBusy'] and track['state'] == 'stopped':
            break
        time.sleep(.02)
    else:
        raise AssertionError(('WAV load did not settle', status))
    assert track['length'] == length, track
    assert track['sourceChannels'] == 2, track
    assert track['startDelay'] == 0, track
    assert track['name'] == name, track
    assert status['loadRequest'] == reply['requestId'], status
    assert status['loadStatus'].startswith('Loaded WAV'), status
    return status, track


load_and_wait('4', 3, wav_path, 'rate441', 8)
load_and_wait('5', 4, float_path, 'float441', 8)
print('PASS external PCM24/float32 WAV CLI: exact admission receipts, settled stopped/start0 stereo targets and native status')
