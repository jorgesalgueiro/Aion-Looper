"""External development CLI, actual production PCM24 and float32 WAV load admission."""
import json
from pathlib import Path
import subprocess
import sys
import time

root, instance, wav_path, float_path, mismatch_path = sys.argv[1:6]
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


def wait_export(track_number, filename, *extra):
    reply = cli('export', track_number, filename, *extra)
    assert reply['ok'], reply
    for _ in range(500):
        status = cli('status')
        if not status['exportBusy']:
            assert status['exportStatus'] == 'WAV saved', status
            return status
        time.sleep(.02)
    raise AssertionError(('WAV export did not settle', status))


load_and_wait('4', 3, wav_path, 'rate441', 8)
load_and_wait('5', 4, float_path, 'float441', 8)
# A 48 kHz file reaches this 44.1 kHz engine through the shared conversion path.
load_and_wait('9', 8, mismatch_path, 'stereo', 7)
# Actual CLI export: explicit format-3 float32 preserves the imported bits, while
# the default remains the original PCM16 encoding.
wait_export('5', 'CliFloat.wav', '--format', 'float32')
source = Path(float_path).read_bytes()
assert source[36:40] == b'data' and int.from_bytes(source[40:44], 'little') == 8 * 2 * 4
exported = (Path(root) / 'CliFloat.wav').read_bytes()
assert exported[0:4] == b'RIFF' and exported[8:12] == b'WAVE', exported[:12]
assert int.from_bytes(exported[4:8], 'little') == len(exported) - 8
assert exported[12:16] == b'fmt ' and int.from_bytes(exported[16:20], 'little') == 16
assert int.from_bytes(exported[20:22], 'little') == 3, exported[20:22]
assert int.from_bytes(exported[22:24], 'little') == 2
assert int.from_bytes(exported[24:28], 'little') == 44100
assert int.from_bytes(exported[28:32], 'little') == 44100 * 2 * 4
assert int.from_bytes(exported[32:34], 'little') == 2 * 4
assert int.from_bytes(exported[34:36], 'little') == 32
assert exported[36:40] == b'fact' and int.from_bytes(exported[40:44], 'little') == 4
assert int.from_bytes(exported[44:48], 'little') == 8
assert exported[48:52] == b'data' and int.from_bytes(exported[52:56], 'little') == 8 * 2 * 4
assert len(exported) == 56 + 8 * 2 * 4
assert exported[56:] == source[44:44 + 8 * 2 * 4], 'float32 export must preserve exact imported sample bits'
wait_export('5', 'CliDefault.wav')
default = (Path(root) / 'CliDefault.wav').read_bytes()
assert len(default) == 44 + 8 * 2 * 2
assert default[0:4] == b'RIFF' and default[8:12] == b'WAVE'
assert int.from_bytes(default[20:22], 'little') == 1 and int.from_bytes(default[34:36], 'little') == 16
assert int.from_bytes(default[24:28], 'little') == 44100
assert int.from_bytes(default[40:44], 'little') == 8 * 2 * 2
assert any(default[44:]), 'default PCM16 export contains the loaded audio'
print('PASS external PCM24/float32 WAV CLI: exact admission receipts, settled stopped/start0 stereo targets, native status, optional float32 export bytes, default PCM16 compatibility and 48 -> 44.1 kHz converted admission')
