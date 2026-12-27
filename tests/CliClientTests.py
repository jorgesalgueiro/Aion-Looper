"""External CLI -> local mailbox -> actual processor, driven by JUCE test loop."""
import atexit
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import threading
import uuid

root = Path(sys.argv[1])
first, second = sys.argv[2:4]
_cleanup_complete = False

def _cleanup_cli_test_temps():
    # Always remove script-owned scratch mailbox state. On any failure also
    # remove our isolated cli-test-* checkout root and server instance mailboxes
    # so aborted runs leave no untracked mailbox directories behind. On success
    # the owning C++ fixture still verifies server shutdown cleanup itself.
    shutil.rmtree(root / 'unanswered-test', ignore_errors=True)
    if not _cleanup_complete and root.name.startswith('cli-test-'):
        shutil.rmtree(root, ignore_errors=True)

atexit.register(_cleanup_cli_test_temps)
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'
spec = importlib.util.spec_from_file_location('aion_cli', client)
api = importlib.util.module_from_spec(spec)
spec.loader.exec_module(api)

def cli(*args, instance=first, code=0):
    command = [sys.executable, str(client), '--root', str(root)]
    if instance:
        command += ['--instance', instance]
    process = subprocess.run(command + list(args), capture_output=True, encoding='utf-8', timeout=8)
    assert process.returncode == code, (command, args, process.returncode, process.stdout, process.stderr)
    return json.loads(process.stdout if process.stdout else process.stderr)

def state(expected):
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        view = cli('status')
        if view['tracks'][0]['state'] == expected:
            return view
        time.sleep(.02)
    raise AssertionError(('state timeout', expected, view['tracks'][0]))

listed = cli('instances', instance=None)
assert {item['instance'] for item in listed} == {first, second}
assert not cli('status', instance=None, code=2)['ok']
assert cli('status')['masterGain'] == .5
assert cli('status', instance=second)['masterGain'] == .5
if cli('status').get('audioReady'):
    assert cli('drone', 'solo', '0')['droneSoloId'] == 0
    view = cli('status')
    assert view['droneSoloId'] == 0 and view['drones'][0]['solo'] and not view['drones'][1]['solo']
    assert cli('drone', 'get', '0')['drone']['solo'] == True
    assert cli('drone', 'get')['droneSoloId'] == 0
    assert cli('drone', 'solo', '0', 'on')['droneSoloId'] == 0
    assert cli('drone', 'solo', '0', 'off')['droneSoloId'] == -1
    assert cli('drone', 'solo', '0')['droneSoloId'] == 0
    assert cli('drone', 'solo', '0')['droneSoloId'] == -1
    assert not cli('drone', 'solo', '99', code=1)['ok']
    assert cli('status')['droneSoloId'] == -1
assert cli('parameter', 'masterGain', '0.75')['ok']
assert cli('status')['masterGain'] == .75
assert not cli('parameter', 'masterGain', '3', code=1)['ok']
assert cli('parameter', 'syncMode', '0')['ok']
assert cli('parameter', 'autoPlayAfterRecord', '0')['ok']
assert not cli('loop', 'play', '1', code=1)['ok']  # Queue acceptance is not application success.
assert cli('loop', 'record', '1')['applied']
state('recording');time.sleep(.12)
assert cli('loop', 'finish', '1')['applied']
assert state('stopped')['tracks'][0]['length'] > 0
assert cli('rename', '1', 'CLI Ω loop')['ok']
assert cli('status')['tracks'][0]['name'] == 'CLI Ω loop'
assert cli('loop', 'play', '1')['applied'];state('playing')
assert cli('loop', 'stopImmediate', '1')['applied'];state('stopped')
# Use the actual user command in both newly admitted non-playing states. The
# distant grid keeps this about admission, independent of wall-clock jitter;
# engine and pointer fixtures separately render beyond the obsolete deadline.
stored = cli('status')['tracks'][0]
for parameter, value in (('syncBpm', '30'), ('syncBars', '8'), ('syncMode', '1')):
    assert cli('parameter', parameter, value)['ok']
assert cli('loop', 'play', '1')['applied']
queued = state('queued')['tracks'][0]
assert not queued['queuedSourceReady'] and queued['scheduledFrame'] > 0
for previous in ('queued', 'stopping'):
    assert cli('loop', 'retrigger', '1')['applied'], previous
    fresh = state('playing')['tracks'][0]
    assert not fresh['scheduledFrame'] and not fresh['phaseApplyFrame'] and not fresh['stopPending']
    for field in ('length', 'waveformId', 'undoCount', 'redoCount'):
        assert fresh[field] == stored[field], (previous, field)
    if previous == 'queued':
        assert cli('loop', 'stop', '1')['applied'];state('stopping')
assert cli('loop', 'stopImmediate', '1')['applied'];state('stopped')
assert cli('parameter', 'syncMode', '0')['ok']
print('PASS: external CLI RTRG starts unborn queued/stopping sources immediately and preserves stored audio/history')
assert cli('parameter', 'syncBpm', '120')['ok']
assert cli('parameter', 'syncNum', '1')['ok']
# Native tracker shares the same running-app command/state path as the GUI.
def wait_tracker(expected):
    deadline = time.monotonic() + 3
    view = cli('tracker', 'status')['tracker']
    while time.monotonic() < deadline and bool(view['playing']) != expected:
        time.sleep(.02)
        view = cli('tracker', 'status')['tracker']
    assert bool(view['playing']) == expected, view
    return view
assert cli('tracker', 'set', '0', '--rows', '2', '--data', '{"0_0":"MUT","1_0":"UNM"}')['ok']
assert cli('tracker', 'playlist', '0')['ok']
assert cli('tracker', 'mode', 'pattern')['ok']
assert cli('tracker', 'play', '--pattern', '0')['ok']
wait_tracker(True)
assert cli('tracker', 'stop')['ok']
stopped_view = wait_tracker(False)
assert stopped_view['row'] == 0 and stopped_view['playlistIndex'] == 0, stopped_view
# Real loop-target rows: ON starts the stored loop at the row, OFF stops it.
assert cli('tracker', 'set', '0', '--rows', '1', '--data', '{"0_0":"ON"}')['ok']
assert cli('tracker', 'play', '--mode', 'pattern', '--pattern', '0', '--row', '0')['ok']
state('playing')
assert cli('tracker', 'stop')['ok']; wait_tracker(False)
assert cli('status')['tracks'][0]['state'] == 'playing'
assert cli('tracker', 'set', '0', '--rows', '1', '--data', '{"0_0":"OFF"}')['ok']
assert cli('tracker', 'play', '--mode', 'pattern', '--pattern', '0', '--row', '0')['ok']
state('stopped')
assert cli('tracker', 'stop')['ok']; wait_tracker(False)
# CLI pause -> play without flags resumes the audio-retained next-row cursor.
assert cli('tracker', 'set', '0', '--rows', '4', '--data', '{"0_0":"MUT","1_0":"UNM","2_0":"MUT","3_0":"UNM"}')['ok']
assert cli('tracker', 'mode', 'pattern')['ok']
assert cli('tracker', 'select', '0')['ok']
assert cli('tracker', 'play')['ok']
wait_tracker(True)
deadline = time.monotonic() + 4
while time.monotonic() < deadline:
    live = cli('tracker', 'status')['tracker']
    if live['playing'] and 1 <= live['row'] <= 2:
        break
    time.sleep(.02)
assert live['playing'] and 1 <= live['row'] <= 2, live
assert cli('tracker', 'pause')['ok']
paused = wait_tracker(False)
assert paused['row'] >= 1, paused
retained_row = paused['row']
assert cli('tracker', 'play')['ok']
resumed = wait_tracker(True)
assert resumed['row'] >= retained_row and resumed['row'] != 0, (paused, resumed)
assert cli('tracker', 'stop')['ok']; wait_tracker(False)
# Original .trk save/load roundtrip and malformed-file rollback keep shared state intact.
with tempfile.TemporaryDirectory() as directory:
    song_path = Path(directory) / 'cli-song.trk'
    bad_path = Path(directory) / 'bad-song.trk'
    narrow_path = Path(directory) / 'narrow.trk'
    wide_path = Path(directory) / 'wide.trk'
    assert cli('tracker', 'set', '0', '--rows', '2', '--data', '{"0_0":"MUT","1_1":"UNM"}')['ok']
    assert cli('tracker', 'playlist', '0')['ok']
    exported = cli('tracker', 'save', str(song_path))
    assert exported['ok'] and exported['patterns'] == 1, exported
    saved = json.loads(song_path.read_text(encoding='utf-8'))
    assert saved['type'] == 'ascii_tracker_song' and saved['loopColumns'] == 20 and saved['droneColumns'] == 0
    assert saved['patterns'][0]['rows'] == 2 and saved['patterns'][0]['data'] == {'0_0': 'MUT', '1_1': 'UNM'}
    assert cli('tracker', 'set', '0', '--rows', '1', '--data', '{"0_0":"OFF"}')['ok']
    assert cli('tracker', 'add')['ok']
    loaded = cli('tracker', 'load', str(song_path))
    assert loaded['ok'] and len(loaded['song']['patterns']) == 1 and loaded['song']['patterns'][0]['data']['1_1'] == 'UNM', loaded
    assert loaded['tracker']['selectedPattern'] == 0 and loaded['tracker']['row'] == 0 and loaded['tracker']['playlistIndex'] == 0
    # Narrow/wide original songs prune unsupported columns identically to the GUI/native import.
    narrow_path.write_text(json.dumps({
        'type': 'ascii_tracker_song', 'loopColumns': 4, 'playlist': [0],
        'patterns': [{'rows': 1, 'data': {'0_0': 'ON', '0_3': 'MUT', '0_4': 'UNM', '0_19': 'LOP', '0_20': 'OFF'}}]
    }), encoding='utf-8')
    narrow = cli('tracker', 'load', str(narrow_path))
    assert narrow['ok'] and narrow['song']['patterns'][0]['data'] == {'0_0': 'ON', '0_3': 'MUT'}, narrow
    wide_path.write_text(json.dumps({
        'type': 'ascii_tracker_song', 'loopColumns': 20, 'playlist': [0],
        'patterns': [{'rows': 2, 'data': {'0_0': 'ON', '1_19': 'LOP', '0_20': 'MUT', '1_25': 'OFF'}}]
    }), encoding='utf-8')
    wide = cli('tracker', 'load', str(wide_path))
    assert wide['ok'] and wide['song']['patterns'][0]['data'] == {'0_0': 'ON', '1_19': 'LOP'}, wide
    # Loading while playing stops playback, selects pattern zero and resets the row cursor.
    assert cli('tracker', 'play', '--mode', 'pattern', '--pattern', '0')['ok']
    wait_tracker(True)
    replaced = cli('tracker', 'load', str(song_path))
    assert replaced['ok'] and not replaced['tracker']['playing'], replaced
    settled = wait_tracker(False)
    assert settled['row'] == 0 and settled['playlistIndex'] == 0 and settled['selectedPattern'] == 0, settled
    before = cli('tracker', 'get')
    bad_path.write_text(json.dumps({
        'type': 'ascii_tracker_song', 'patterns': [
            {'rows': 1, 'data': {'0_0': 'ON'}}, {'rows': 1, 'data': {'0_0': 'BOGUS'}}]
    }), encoding='utf-8')
    rejected = cli('tracker', 'load', str(bad_path), code=2)
    assert not rejected['ok']
    after = cli('tracker', 'get')
    assert after['song'] == before['song'] and after['tracker']['revision'] == before['tracker']['revision']
print('PASS: external CLI starts/stops native tracker loop targets, preserves pause/resume cursor, prunes .trk import columns, resets/selects while playing and validates rollback')
assert cli('midi', 'enable', '--data', '{"enabled":false}')['ok']
assert cli('midi', 'clear', '--data', '{"target":0}')['ok']
assert not cli('request', '{"operation":"not-a-feature"}', code=1)['ok']
assert not cli('request', '{"operation":"loop","action":"clear","track":0,"generation":0,"expiresAt":0}', code=1)['ok']
endpoints = {info['instance']: (path, info) for path, info in api.instances(root)}
directory, metadata = endpoints[first]
with api.client_lock(directory):
    try:
        with api.client_lock(directory, timeout=.03):
            raise AssertionError('Concurrent client acquired occupied mailbox')
    except RuntimeError as error:
        assert 'busy' in str(error)
try:
    api.invoke(endpoints[first], {'operation':'renameLoop', 'track':0, 'name':'x' * api.MAX_REQUEST})
    raise AssertionError('Oversized client request accepted')
except ValueError:
    pass
dead = root / 'unanswered-test'
dead.mkdir()
try:
    api.invoke((dead, metadata), {'operation':'snapshot'}, timeout=.1)
    raise AssertionError('Unanswered request did not time out')
except RuntimeError as error:
    assert 'may have executed' in str(error)
finally:
    for name in ('client.lock', 'request.json'):
        (dead / name).unlink(missing_ok=True)
    dead.rmdir()
for forged in ({'protocol':True, 'result':{'ok':True}}, {'protocol':1, 'result':[]}, {'protocol':1, 'result':{'ok':1}}):
    dead.mkdir();errors=[]
    def respond():
        try:
            deadline=time.monotonic()+5
            while time.monotonic()<deadline:
                try:
                    request=json.loads((dead/'request.json').read_text(encoding='utf-8'))
                    break
                except (FileNotFoundError, PermissionError):
                    time.sleep(.001)
            else:
                raise AssertionError('Mock reply fixture never received its request')
            temporary=dead/'response-test.tmp'
            temporary.write_text(json.dumps(dict(forged,id=request['id'])),encoding='utf-8')
            os.replace(temporary,dead/'response.json')
        except Exception as error:
            errors.append(error)
    responder=threading.Thread(target=respond);responder.start()
    try:
        api.invoke((dead,metadata),{'operation':'snapshot'},timeout=2)
        raise AssertionError('Invalid reply schema was accepted')
    except RuntimeError as error:
        assert 'schema' in str(error)
    finally:
        responder.join();assert not errors,errors
        for name in ('client.lock','request.json','response.json'):
            (dead/name).unlink(missing_ok=True)
        dead.rmdir()

def raw(packet):
    with api.client_lock(directory):
        (directory / 'response.json').unlink(missing_ok=True)
        temporary = directory / 'test-envelope.tmp'
        temporary.write_text(json.dumps(packet), encoding='utf-8')
        os.replace(temporary, directory / 'request.json')
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            try:
                reply = json.loads((directory / 'response.json').read_text(encoding='utf-8'))
                if reply['id'] == packet['id']:
                    return reply['result']
            except (FileNotFoundError, PermissionError):
                pass
            time.sleep(.01)
        raise AssertionError('Raw envelope not answered')

packet = {'protocol':1, 'id':uuid.uuid4().hex, 'token':metadata['token'],
          'expiresAt':int(time.time()*1000)+4000, 'request':{'operation':'toggleMetronome'}}
result = raw(packet)
assert result['ok']
assert raw(packet) == result  # Exact retry nonce does not toggle twice.
assert cli('status')['metronomeEnabled'] == result['enabled']
packet['id'] = uuid.uuid4().hex;packet['expiresAt'] = 1
assert not raw(packet)['ok']
packet['id'] = uuid.uuid4().hex;packet['expiresAt'] = int(time.time()*1000)+4000;packet['protocol'] = 2
assert not raw(packet)['ok']
packet['protocol'] = 1
packet['id'] = uuid.uuid4().hex;packet['protocol'] = True
assert not raw(packet)['ok']
packet['protocol'] = 1
packet['id'] = uuid.uuid4().hex;packet['expiresAt'] = int(time.time()*1000)+4000;packet['token'] = 'wrong'
assert not raw(packet)['ok']
for malformed in (' ' * (api.MAX_REQUEST + 1), '[' * 40 + '0' + ']' * 40, b'\xff', b'{}\x00{}'):
    with api.client_lock(directory):
        (directory / 'response.json').unlink(missing_ok=True)
        temporary = directory / 'test-envelope.tmp'
        temporary.write_bytes(malformed if isinstance(malformed, bytes) else malformed.encode('utf-8'))
        os.replace(temporary, directory / 'request.json')
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            try:
                assert not json.loads((directory / 'response.json').read_text())['result']['ok']
                break
            except (FileNotFoundError, PermissionError):
                time.sleep(.01)
        else:
            raise AssertionError('Malformed envelope not answered')
assert cli('status')['masterGain'] == .75
assert cli('status')['metronomeEnabled'] == result['enabled']
assert cli('status')['tracks'][0]['name'] == 'CLI Ω loop'
assert cli('status', instance=second)['tracks'][0]['state'] == 'empty'
# Native tap tempo: the running app timestamps every CLI tap itself. The first
# tap only arms; a later tap applies through the shared BPM parameter.
tap_before = cli('status')['syncBpm']
first_tap = cli('tap')
assert first_tap['ok'] and first_tap['status'] == 'armed'
assert first_tap['syncBpm'] == tap_before == first_tap['bpm']
time.sleep(.45)
applied_tap = api.invoke(endpoints[first], {'operation': 'tapTempo'})
assert applied_tap['ok'] and applied_tap['status'] == 'applied', applied_tap
assert 60 <= applied_tap['bpm'] <= 200, applied_tap
assert applied_tap['syncBpm'] == applied_tap['bpm'], applied_tap
assert cli('status')['syncBpm'] == applied_tap['bpm']
assert cli('parameter', 'syncBpm', '120')['ok']
fresh_tap = api.invoke(endpoints[first], {'operation': 'tapTempo'})
assert fresh_tap['status'] == 'armed' and fresh_tap['bpm'] == 120, fresh_tap
print('PASS: external CLI tap tempo shares the native monotonic estimator, arms on first tap and applies accepted BPM')
# Bounded .trk transport: the 32 KiB request envelope and 2 MiB reply limits are
# explicit native/CLI behavior, not an unbounded original .trk roundtrip claim.
def envelope_size(song):
    packet = {'protocol': 1, 'token': metadata['token'], 'id': '0' * 32,
              'expiresAt': int(time.time() * 1000) + 4000,
              'request': {'operation': 'tracker', 'action': 'load', 'song': song}}
    return len(json.dumps(packet, ensure_ascii=False, allow_nan=False).encode('utf-8'))
def large_song(target):
    keys = [f'{row}_{column}' for row in range(512) for column in range(20)]
    data = {}
    song = {'type': 'ascii_tracker_song', 'loopColumns': 20, 'playlist': [0],
            'patterns': [{'rows': 512, 'data': data}]}
    low, high = 0, len(keys)
    while low < high:
        middle = (low + high) // 2
        data.clear(); data.update({keys[index]: 'ON' for index in range(middle)})
        if envelope_size(song) < target:
            low = middle + 1
        else:
            high = middle
    data.clear(); data.update({keys[index]: 'ON' for index in range(low)})
    assert envelope_size(song) >= target
    return song
near_view = api.invoke(endpoints[first], {'operation': 'tracker', 'action': 'load',
                                          'song': large_song(api.MAX_REQUEST - 512)})
assert near_view['ok'] and near_view['song']['patterns'][0]['rows'] == 512
assert near_view['song']['patterns'][0]['data']['0_0'] == 'ON'
before_over = api.invoke(endpoints[first], {'operation': 'tracker', 'action': 'get'})
try:
    api.invoke(endpoints[first], {'operation': 'tracker', 'action': 'load',
                                  'song': large_song(api.MAX_REQUEST + 512)})
    raise AssertionError('Oversized .trk load accepted')
except ValueError as error:
    assert '32768' in str(error) and 'no command was submitted' in str(error), error
after_over = api.invoke(endpoints[first], {'operation': 'tracker', 'action': 'get'})
assert after_over['song'] == before_over['song'] and after_over['tracker']['revision'] == before_over['tracker']['revision']
oversized_packet = {'protocol': 1, 'id': uuid.uuid4().hex, 'token': metadata['token'],
                    'expiresAt': int(time.time() * 1000) + 4000,
                    'request': {'operation': 'tracker', 'action': 'load', 'song': large_song(api.MAX_REQUEST + 1024)}}
assert len(json.dumps(oversized_packet, ensure_ascii=False, allow_nan=False).encode('utf-8')) > api.MAX_REQUEST
raw_oversized = None
with api.client_lock(directory):
    (directory / 'response.json').unlink(missing_ok=True)
    temporary = directory / 'test-envelope.tmp'
    temporary.write_text(json.dumps(oversized_packet), encoding='utf-8')
    os.replace(temporary, directory / 'request.json')
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        try:
            raw_oversized = json.loads((directory / 'response.json').read_text(encoding='utf-8'))['result']
            break
        except (FileNotFoundError, PermissionError):
            time.sleep(.01)
assert raw_oversized is not None and not raw_oversized['ok'] and 'exceeds byte limit' in raw_oversized['error'], raw_oversized
after_raw = api.invoke(endpoints[first], {'operation': 'tracker', 'action': 'get'})
assert after_raw['song'] == before_over['song'] and after_raw['tracker']['revision'] == before_over['tracker']['revision']
for pattern_index in range(16):
    packed = raw({'protocol': 1, 'id': uuid.uuid4().hex, 'token': metadata['token'],
                  'expiresAt': int(time.time() * 1000) + 4000,
                  'request': {'operation': 'tracker', 'action': 'setPattern', 'index': pattern_index,
                              'rows': 512, 'data': 'N' * (512 * 20)}})
    assert packed['ok'], packed
oversized_reply = raw({'protocol': 1, 'id': uuid.uuid4().hex, 'token': metadata['token'],
                       'expiresAt': int(time.time() * 1000) + 4000,
                       'request': {'operation': 'tracker', 'action': 'get'}})
assert not oversized_reply['ok'] and 'reply exceeds byte limit' in oversized_reply['error'], oversized_reply
assert raw({'protocol': 1, 'id': uuid.uuid4().hex, 'token': metadata['token'],
            'expiresAt': int(time.time() * 1000) + 4000,
            'request': {'operation': 'tracker', 'action': 'clear'}})['ok']
print('PASS: external CLI bounded .trk request/reply limits reject oversized documents/replies explicitly without mutation and accept near-limit documents')
print('PASS: external CLI instance routing, production parameter/record/play/stop/MIDI/name actions, Unicode, native rejection, expiry/auth/size/depth and duplicate-nonce isolation')
_cleanup_complete = True
