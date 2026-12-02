"""External development CLI against the production full-preset transaction.

Every command is a real tools/aion.py subprocess talking to the LocalCommandServer
owned by the production Processor in the test host. The one in-process `observe`
call uses the same public CLI mailbox protocol (aion.invoke) to inspect the exact
pending identity quickly; it does not fabricate state, receipts or audio.
"""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import time

root, instance = sys.argv[1:3]
tools = Path(__file__).resolve().parent.parent / 'tools'
spec = importlib.util.spec_from_file_location('aion_cli', tools / 'aion.py')
aion = importlib.util.module_from_spec(spec)
spec.loader.exec_module(aion)
endpoints = [entry for entry in aion.instances(Path(root)) if entry[1]['instance'] == instance]
assert len(endpoints) == 1, endpoints
endpoint = endpoints[0]


def observe():
    return aion.invoke(endpoint, {'operation': 'snapshot'})


def cli(*args, code=0, timeout=20):
    result = subprocess.run([sys.executable, str(tools / 'aion.py'), '--root', root,
                             '--instance', instance, *args], capture_output=True, text=True,
                            encoding='utf-8', timeout=timeout)
    assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
    return json.loads(result.stdout) if result.stdout.strip() else {}


def popen(*args):
    return subprocess.Popen([sys.executable, str(tools / 'aion.py'), '--root', root,
                             '--instance', instance, *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, encoding='utf-8')


def wait_paused(*, paused):
    marker = Path(root) / 'pause-audio'
    ack = Path(root) / 'audio-paused'
    if paused:
        marker.write_text('1')
    else:
        marker.unlink(missing_ok=True)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if paused == ack.exists():
            return
        time.sleep(.005)
    raise AssertionError('test host did not acknowledge paused=' + str(paused))


def wait_pending(timeout=3.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = observe()
        if state.get('fullPresetPending'):
            return state
        time.sleep(.002)
    raise AssertionError('full preset admission was never observed')


def wait_terminal(request_id, timeout=8.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = observe()
        terminal = state.get('fullPresetTerminal') or {}
        if terminal.get('present') and terminal.get('request') == request_id:
            return state
        time.sleep(.005)
    raise AssertionError('terminal for request ' + str(request_id) + ' was not observed')


expected = ['Init / Clean', 'Voice (Lead)', 'Drums (Punch)', 'Bass (Solid)', 'Guitar (Acoustic)',
            'Guitar (Rock)', 'Guitar (Psychedelic)', 'Guitar (Noise)', 'Style: Dub', 'Style: Noise Rock',
            'Lo-Fi Tape', 'Ambient Wash', 'Ambient Pad', 'Electronic Pulse', 'Cinematic Score',
            'Drone (Deep Space)', 'Exp (Glitch Texture)', 'Style: Experimental', 'Style: Rock',
            'Master (Glue)', 'Voice (Radio)']
catalog = cli('fullpreset', '20', 'list')['presets']
assert [entry['name'] for entry in catalog] == expected, [entry['name'] for entry in catalog]
assert sum(1 for entry in catalog if entry['available']) == 18
assert [entry['name'] for entry in catalog if not entry['available']] == [
    'Guitar (Noise)', 'Ambient Wash', 'Drone (Deep Space)']
assert all(entry['status'] == 'needsDecision' and entry['reason'] for entry in catalog if not entry['available'])
assert all(entry['status'] == 'ready' for entry in catalog if entry['available'])
print('PASS external full preset CLI list: original 21 order, 18 available, three exact Machine reasons')

# Deterministic busy rejection and terminal identity: pause audio so the first
# admitted request remains pending, then the second CLI command must be refused
# before admission without erasing the first request's identity.
wait_paused(paused=True)
first = popen('fullpreset', '20', 'apply', '--name', 'Voice (Lead)')
pending = wait_pending()
request_id = pending['fullPresetRequest']
assert pending['fullPresetTarget'] == 19 and pending['fullPresetStatus'] == 'queued', pending
assert pending['fullPresetAudioReady'] is False and pending['fullPresetCallbackSerial'] == 0
busy = cli('fullpreset', '20', 'apply', '--name', 'Ambient Pad', code=1)
assert busy['ok'] is False and not busy.get('applied') and not busy.get('queued'), busy
assert 'busy' in (busy.get('error') or '').lower() or 'unavailable' in (busy.get('error') or '').lower(), busy
still = observe()
assert still['fullPresetPending'] and still['fullPresetRequest'] == request_id, still
assert still['fullPresetStatus'] == 'queued' and still['fullPresetAudioReady'] is False
wait_paused(paused=False)
out, err = first.communicate(timeout=20)
result = json.loads(out)
assert first.returncode == 0, (first.returncode, out, err)
assert result['applied'] and result['status'] == 'ready' and result['accepted'] is True
assert result['audioReady'] is True and result['requestId'] == request_id and result['target'] == 19
state = wait_terminal(request_id)
terminal = state['fullPresetTerminal']
assert terminal['status'] == 'ready' and terminal['accepted'] is True and terminal['audioReady'] is True
assert terminal['target'] == 19 and terminal['generation'] == pending['fullPresetGeneration']
print('PASS external full preset CLI busy rejection and exact request/target/generation completion')

status = cli('status')
track = status['tracks'][19]
assert track['name'] == 'Voice (Lead)', track['name']
assert track['signalChain'] == 'CQBATFODVKZG'
assert track['equalizer']['enabled'] and abs(track['equalizer']['values']['p1Freq'] - 1200) < 1e-9
assert track['compressor']['enabled'] and abs(track['compressor']['values']['threshold'] + 18) < 1e-9
assert track['reverb']['enabled'] and abs(track['reverb']['values']['mix'] - 0.22) < 1e-9
assert status['tracks'][0]['signalChain'] == 'QCATFODBVKZG'
assert abs(status['tracks'][0]['equalizer']['values']['p1Freq'] - 1000) < 1e-9
print('PASS external full preset CLI adopted exact EQ/compressor/reverb/chain and left a nonmember track')

# Custom UTF-8 names survive the factory commit; unavailable/invalid names fail
# without touching the committed state.
# A Windows console decodes non-ASCII argv with the ANSI code page, so the
# UTF-8 name is installed through the same production mailbox protocol as the
# CLI (no shell re-encoding). Everything that READS it stays an external CLI.
assert aion.invoke(endpoint, {'operation': 'renameLoop', 'track': 1, 'name': 'Mine Ñandú'})['ok']
applied = cli('fullpreset', '2', 'apply', '--name', 'Voice (Lead)')
assert applied['applied'] and applied['status'] == 'ready'
_custom = cli('status')['tracks'][1]
assert _custom['name'] == 'Mine Ñandú', _custom['name']
for name in ('Ambient Wash', 'Drone (Deep Space)', 'Not A Factory Preset'):
    rejected = cli('fullpreset', '20', 'apply', '--name', name, code=1)
    assert rejected['ok'] is False and not rejected.get('applied'), rejected
assert cli('status')['tracks'][19]['signalChain'] == 'CQBATFODVKZG'
print('PASS external full preset CLI custom UTF-8 name, unavailable/invalid names and unchanged state')

# A newer accepted manual edit is not replayed over by CLI status/preset activity
# on other tracks, and remains authoritative until an explicit new command.
assert cli('chain', '20', 'set', 'Q')['applied']
assert cli('status')['tracks'][19]['signalChain'] == 'Q'
assert cli('fullpreset', '7', 'apply', '--name', 'Ambient Pad')['applied']
assert cli('status')['tracks'][19]['signalChain'] == 'Q'
assert cli('status')['tracks'][6]['signalChain'] == 'KQBVDG'
print('PASS external full preset CLI preserves a newer manual chain edit across later factory work')

# Unconfirmed outcome: with audio paused the request stays pending, so the CLI
# must report failure/unconfirmed rather than an implicit success. After resume
# the production transaction still completes (no stranded request).
wait_paused(paused=True)
late = cli('fullpreset', '5', 'apply', '--name', 'Style: Dub', code=1, timeout=30)
assert late['ok'] is False and not late.get('applied'), late
assert 'unconfirmed' in (late.get('error') or ''), late
assert late['requestId'] > 0 and late['target'] == 4
late_id = late['requestId']
wait_paused(paused=False)
state = wait_terminal(late_id)
assert state['fullPresetTerminal']['status'] == 'ready' and state['fullPresetTerminal']['accepted'] is True
assert state['tracks'][4]['signalChain'] == 'DQCATFOBVKZG'
print('PASS external full preset CLI unconfirmed timeout is never success and the admitted transaction still commits')
