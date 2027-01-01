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


def wait_pending(timeout=3.0, proc=None):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = observe()
        if state.get('fullPresetPending'):
            return state
        if proc is not None and proc.poll() is not None:
            out, err = proc.communicate(timeout=5)
            raise AssertionError('full preset admission ended before it was observed: '
                                 + (out or '') + (err or ''))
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


def wait_generation(previous, timeout=8.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = observe()
        if state.get('generation') != previous:
            return state
        time.sleep(.005)
    raise AssertionError('the audio generation did not change')


def wait_track(track, predicate, timeout=8.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = observe()
        if predicate(state['tracks'][track]):
            return state
        time.sleep(.005)
    raise AssertionError('track ' + str(track) + ' did not reach the expected state')


def reprepare():
    marker = Path(root) / 'reprepare-audio'
    ack = Path(root) / 'reprepare-ack'
    ack.unlink(missing_ok=True)
    marker.write_text('1')
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if ack.exists():
            return
        time.sleep(.005)
    raise AssertionError('the test host did not reprepare audio')


FX_KEYS = ('signalChain', 'equalizer', 'compressor', 'drives', 'delay', 'reverb',
           'dusk', 'zigZ', 'griz', 'arp')


def same_settings(get_reply, status_reply, index):
    view = status_reply['tracks'][index]
    for key in FX_KEYS:
        assert get_reply['settings'][key] == view[key], (
            key, get_reply['settings'][key], view[key])


expected = ['Init / Clean', 'Voice (Lead)', 'Drums (Punch)', 'Bass (Solid)', 'Guitar (Acoustic)',
            'Guitar (Rock)', 'Guitar (Psychedelic)', 'Guitar (Noise)', 'Style: Dub', 'Style: Noise Rock',
            'Lo-Fi Tape', 'Ambient Wash', 'Ambient Pad', 'Electronic Pulse', 'Cinematic Score',
            'Drone (Deep Space)', 'Exp (Glitch Texture)', 'Style: Experimental', 'Style: Rock',
            'Master (Glue)', 'Voice (Radio)', 'Vocal Air', 'Guitar Crunch', 'Bass Heavy', 'Dub Echo',
            'Arp Cascade', 'Ethereal', 'Drone Void', 'Drone Grit', 'Industrial Drums', 'Master Glue']
catalog = cli('fullpreset', '20', 'list')['presets']
assert [entry['name'] for entry in catalog] == expected, [entry['name'] for entry in catalog]
assert sum(1 for entry in catalog if entry['available']) == 28
assert [entry['name'] for entry in catalog if not entry['available']] == [
    'Guitar (Noise)', 'Ambient Wash', 'Drone (Deep Space)']
assert all(entry['status'] == 'needsDecision' and entry['reason'] for entry in catalog if not entry['available'])
assert all(entry['status'] == 'ready' for entry in catalog if entry['available'])
print('PASS external full preset CLI list: 31 grouped legacy+curated entries, 28 available, three exact Machine reasons')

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

# State before the get cases: the manual chain edit, the custom UTF-8 name and
# every admitted transaction above are still authoritative. Asserted here because
# the later get cases intentionally clear/reprepare their own targets.
_point = cli('status')
assert _point['tracks'][19]['signalChain'] == 'Q'
assert _point['tracks'][19]['name'] == 'Voice (Lead)'
assert _point['tracks'][1]['name'] == 'Mine Ñandú'
assert _point['tracks'][4]['signalChain'] == 'DQCATFOBVKZG'
assert _point['tracks'][6]['signalChain'] == 'KQBVDG'
assert _point['tracks'][0]['signalChain'] == 'QCATFODBVKZG'
print('PASS external full preset CLI retained the manual chain, custom name and earlier commits before the get cases')

# ---------------------------------------------------------------------------
# fullpreset TRACK get: read-only projection of the target's CURRENT stored FX
# state plus the exact retained pending/terminal evidence. The list/apply cases
# above are unchanged.
status = cli('status')
applied20 = cli('fullpreset', '20', 'apply', '--name', 'Ambient Pad')
assert applied20['applied'] and applied20['status'] == 'ready', applied20
request20 = applied20['requestId']
status = cli('status')
get20 = cli('fullpreset', '20', 'get')
assert get20['ok'] and get20['track'] == 19, get20
assert get20['generation'] == status['generation']
assert get20['name'] == status['tracks'][19]['name']
assert get20['fullPreset']['pending'] is False and get20['fullPreset']['pendingTarget'] == -1
assert get20['fullPreset']['owned'] is True
out = get20['fullPreset']['outcome']
assert out['present'] and out['phase'] == 'terminal', out
assert out['status'] == 'ready' and out['accepted'] is True and out['audioReady'] is True, out
assert out['settingsMatch'] is True and out['lifecycle'] == 'current', out
assert out['request'] == request20 and out['target'] == 19, out
commit_generation = out['generation']
assert commit_generation == status['generation'], out
same_settings(get20, status, 19)
assert get20['settings']['signalChain'] == 'KQBVDG', get20['settings']['signalChain']
print('PASS external full preset CLI get reports the current owned ready completion and its exact shared settings')

foreign = cli('fullpreset', '1', 'get')
assert foreign['ok'] and foreign['track'] == 0, foreign
assert foreign['fullPreset']['owned'] is False
assert foreign['fullPreset']['outcome']['present'] is False
assert foreign['fullPreset']['outcome']['phase'] == 'none'
assert foreign['fullPreset']['outcome']['request'] == 0
latest = foreign['fullPreset']['latestTerminal']
assert latest['present'] and latest['owned'] is False, latest
assert latest['target'] == 19 and latest['request'] == request20, latest
assert foreign['settings']['signalChain'] == status['tracks'][0]['signalChain'] == 'QCATFODBVKZG'
assert abs(foreign['settings']['equalizer']['values']['p1Freq'] - 1000) < 1e-9
print('PASS external full preset CLI get scopes the owned terminal to its target and returns the foreign target settings')

# Read-only in frozen audio: repeated gets change no request id, terminal or
# confirmed settings, and produce an identical projection.
wait_paused(paused=True)
before = observe()
first_get = cli('fullpreset', '20', 'get')
second_get = cli('fullpreset', '20', 'get')
after = observe()
assert first_get == second_get, (first_get, second_get)
for key in ('lastRequestId', 'generation', 'fullPresetStatus', 'fullPresetRequest',
            'fullPresetAccepted', 'fullPresetPending'):
    assert after[key] == before[key], (key, after[key], before[key])
assert after['fullPresetTerminal'] == before['fullPresetTerminal']
assert after['tracks'] == before['tracks']
same_settings(first_get, before, 19)
wait_paused(paused=False)
print('PASS external full preset CLI get is read-only with frozen audio: no request id, terminal or settings mutation')

# A real clear keeps the historical commit provable while the current stored
# settings and name return to their cleared defaults.
status = cli('status')
epoch = status['tracks'][19]['clearEpoch']
assert cli('loop', 'clear', '20')['applied']
state = wait_track(19, lambda t: t['clearEpoch'] != epoch and t['name'] == '')
after_clear = cli('fullpreset', '20', 'get')
assert after_clear['generation'] == state['generation']
assert after_clear['name'] == '' and after_clear['settings']['name'] == ''
assert after_clear['settings']['signalChain'] == 'QCATFODBVKZG'
cleared_out = after_clear['fullPreset']['outcome']
assert cleared_out['request'] == request20 and cleared_out['status'] == 'ready'
assert cleared_out['accepted'] is True and cleared_out['audioReady'] is True
assert cleared_out['settingsMatch'] is False and cleared_out['lifecycle'] == 'modified', cleared_out
print('PASS external full preset CLI get keeps the proven historical commit after a real DEL/clear')

# A real stopped-lifecycle reprepare moves the audio generation: the terminal
# keeps its admitted generation/audio fact and reports a reconfigured lifecycle.
wait_paused(paused=True)
old_generation = observe()['generation']
reprepare()
wait_paused(paused=False)
state = wait_generation(old_generation)
prepared = cli('fullpreset', '20', 'get')
assert prepared['generation'] == state['generation'] != old_generation
prepared_out = prepared['fullPreset']['outcome']
assert prepared_out['request'] == request20 and prepared_out['target'] == 19
assert prepared_out['generation'] == commit_generation, prepared_out
assert prepared_out['status'] == 'ready' and prepared_out['audioReady'] is True
assert prepared_out['settingsMatch'] is False and prepared_out['lifecycle'] == 'reconfigured', prepared_out
print('PASS external full preset CLI get keeps the admitted generation across a real reprepare')

# Pending evidence: with audio frozen the admitted request is still preparing.
wait_paused(paused=True)
pending_apply = popen('fullpreset', '1', 'apply', '--name', 'Voice (Lead)')
state = wait_pending(proc=pending_apply)
pending_id = state['fullPresetRequest']
pending_get = cli('fullpreset', '1', 'get')
assert pending_get['fullPreset']['pending'] is True
assert pending_get['fullPreset']['pendingRequest'] == pending_id
assert pending_get['fullPreset']['pendingTarget'] == 0
pending_out = pending_get['fullPreset']['outcome']
assert pending_out['phase'] == 'pending' and pending_out['request'] == pending_id
assert pending_out['status'] == 'queued' and pending_out['accepted'] is False
assert pending_out['audioReady'] is False and pending_out['lifecycle'] == 'pending', pending_out
assert pending_get['fullPreset']['latestTerminal']['owned'] is False
wait_paused(paused=False)
out_text, err_text = pending_apply.communicate(timeout=20)
pending_result = json.loads(out_text)
assert pending_apply.returncode == 0, (out_text, err_text)
assert pending_result['applied'] and pending_result['requestId'] == pending_id
ready_get = cli('fullpreset', '1', 'get')
ready_out = ready_get['fullPreset']['outcome']
assert ready_out['phase'] == 'terminal' and ready_out['request'] == pending_id, ready_out
assert ready_out['status'] == 'ready' and ready_out['accepted'] is True
assert ready_out['audioReady'] is True and ready_out['settingsMatch'] is True
assert ready_out['lifecycle'] == 'current', ready_out
assert ready_get['settings']['signalChain'] == 'CQBATFODVKZG'
print('PASS external full preset CLI get distinguishes a pending admission from its own ready completion')

# A newer accepted chain edit on the same target while the preset is pending
# retires the uncommitted transaction: audio never adopted the candidate, so the
# terminal is an explicit non-applied outcome, not a queued/ready claim. This
# exact interleaving uses the same public CLI mailbox protocol in-process so the
# edit is observably accepted before audio resumes; no state is fabricated. The
# audio-committed-then-superseded ordering is covered by the retained native
# controlled-interleaving regression, which can hold message adoption.
wait_paused(paused=True)
supersede_apply = popen('fullpreset', '3', 'apply', '--name', 'Voice (Lead)')
state = wait_pending(proc=supersede_apply)
supersede_id = state['fullPresetRequest']
supersede_generation = state['fullPresetGeneration']
edit = aion.invoke(endpoint, {'operation': 'signalChain', 'action': 'set', 'track': 2, 'order': 'Q',
                              'generation': supersede_generation,
                              'expiresAt': int(time.time() * 1000) + 3000})
assert edit.get('ok'), edit
wait_paused(paused=False)
out_text, err_text = supersede_apply.communicate(timeout=20)
supersede_result = json.loads(out_text)
assert supersede_apply.returncode == 1, (supersede_apply.returncode, out_text, err_text)
assert supersede_result.get('applied') is not True, supersede_result
assert supersede_result.get('status') == 'cancelled', supersede_result
assert supersede_result.get('audioReady') is False, supersede_result
state = wait_terminal(supersede_id)
terminal = state['fullPresetTerminal']
assert terminal['status'] == 'cancelled', terminal
assert terminal['accepted'] is False and terminal['audioReady'] is False, terminal
supersede_get = cli('fullpreset', '3', 'get')
supersede_out = supersede_get['fullPreset']['outcome']
assert supersede_out['request'] == supersede_id and supersede_out['status'] == 'cancelled'
assert supersede_out['accepted'] is False and supersede_out['audioReady'] is False
assert supersede_out['settingsMatch'] is False and supersede_out['lifecycle'] == 'notAdopted', supersede_out
assert supersede_get['settings']['signalChain'] == 'Q'
assert supersede_get['name'] == '' and supersede_get['settings']['name'] == ''
# Recovery: the next supported explicit request still commits normally.
recovered = cli('fullpreset', '3', 'apply', '--name', 'Ambient Pad')
assert recovered['applied'] and recovered['requestId'] > supersede_id, recovered
recovered_get = cli('fullpreset', '3', 'get')
recovered_out = recovered_get['fullPreset']['outcome']
assert recovered_out['request'] == recovered['requestId']
assert recovered_out['status'] == 'ready' and recovered_out['accepted'] is True
assert recovered_out['audioReady'] is True and recovered_out['settingsMatch'] is True
assert recovered_out['lifecycle'] == 'current', recovered_out
assert recovered_get['settings']['signalChain'] == 'KQBVDG'
print('PASS external full preset CLI get reports a superseded uncommitted request honestly and recovers')

for bad in ('0', '21', '-1'):
    result = subprocess.run([sys.executable, str(tools / 'aion.py'), '--root', root,
                             '--instance', instance, 'fullpreset', bad, 'get'],
                            capture_output=True, text=True, timeout=20)
    assert result.returncode == 2, (bad, result.returncode, result.stdout, result.stderr)
print('PASS external full preset CLI get rejects invalid tracks outside the 1..20 convention')
