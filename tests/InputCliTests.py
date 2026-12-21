"""External CLI drives the InputId 0 strip, FX chain and FX preset library."""
import json
from pathlib import Path
import subprocess
import sys

root, instance = sys.argv[1:3]
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'

def cli(*args, code=0):
    result = subprocess.run(
        [sys.executable, str(client), '--root', root, '--instance', instance,
         *map(str, args)],
        capture_output=True, text=True, timeout=8)
    assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
    if code == 2:
        assert result.stderr
        return {'ok': False, 'error': result.stderr}
    return json.loads(result.stdout if result.stdout else result.stderr)

def view():
    return cli('input', 'get')

def strip():
    return view()['input']

def slots():
    return {entry['slot']: entry for entry in strip()['fxSlots']}

loop_before = cli('chain', '20', 'get')['signalChain']
initial = view()
assert initial['input']['inputId'] == 0
assert initial['input']['sourceMode'] == 'stereo'
assert initial['input']['trim'] == 1 and initial['input']['fader'] == 1
assert initial['input']['pan'] == 5 and initial['input']['loopCaptureTap'] == 'wet'
assert initial['monitorLevel'] == 1

# Strip fields and the separate monitor level share the native mixer owner.
assert cli('input', 'set', '--trim', '0.5', '--fader', '1.25', '--pan', '7',
           '--mute', 'on', '--solo', 'on', '--source', 'mono-left',
           '--capture', 'dry')['ok']
strip_now = strip()
assert strip_now['trim'] == .5 and strip_now['fader'] == 1.25 and strip_now['pan'] == 7
assert strip_now['mute'] and strip_now['solo']
assert strip_now['sourceMode'] == 'mono-left' and strip_now['loopCaptureTap'] == 'dry'
assert cli('input', 'monitor', '0.75')['ok'] and view()['monitorLevel'] == .75
assert cli('input', 'set', '--trim', '1', '--fader', '1', '--pan', '5',
           '--mute', 'off', '--solo', 'off', '--source', 'stereo',
           '--capture', 'wet')['ok']
assert cli('input', 'monitor', '1')['ok']

# Malformed values are rejected by the native owner without changing accepted state.
before = view()
assert cli('input', 'set', '--trim', '3', code=1)['error'] == 'Input trim outside range'
assert cli('input', 'set', '--pan', '-1', code=1)['error'] == 'Input pan outside range'
assert cli('input', 'monitor', '3', code=1)['error'] == 'Monitor level outside range'
assert cli('input', 'fx', '--slot', '4', '--enabled', 'on', code=1)['error'] == 'Unsupported input FX slot'
assert cli('input', 'fx', '--slot', '0', '--backend', 'native:nope', code=1)['error'] == 'Unsupported input FX backend'
assert cli('input', 'set', '--source', 'quad', code=2)
after = view()
assert after['input'] == before['input'] and after['monitorLevel'] == before['monitorLevel']

# FX chain and placement edits reuse the native mixer requests.
assert cli('input', 'chain', 'QD')['ok']
chain = slots()
assert chain[0]['backend'] == 'native:eq' and chain[1]['backend'] == 'native:delay'
assert cli('input', 'fx', '--slot', '2', '--backend', 'native:compressor',
           '--enabled', 'on', '--preset', 'drums')['ok']
placed = slots()[2]
assert placed['backend'] == 'native:compressor' and placed['enabled'] and placed['preset']
assert cli('input', 'fx', '--slot', '2', '--parameters',
           '{"threshold": -24, "ratio": 6}')['ok']
assert slots()[2]['preset'] == ''
assert cli('input', 'fx', '--slot', '2', '--preset', 'Nope', code=1)['error'] == 'Unknown input Compressor preset'
assert cli('input', 'fx', '--slot', '2', '--reset')['ok']
assert cli('input', 'fx', '--slot', '0', '--expected-backend', 'native:compressor',
           '--enabled', 'off', code=1)['error'].startswith('Input effect placement changed')
assert cli('input', 'fx', '--slot', '0', '--width-band', '1', '--width-edge', '1800')['ok']
assert cli('input', 'fx', '--slot', '0', '--width-band', '1', code=2)
assert cli('input', 'chain', 'DQ')['ok']
reordered = slots()
assert reordered[0]['backend'] == 'native:delay' and reordered[1]['backend'] == 'native:eq'

# FX-only preset library: save, list, rename, duplicate, move, recall and delete.
assert cli('input', 'chain', 'QC')['ok']
saved = cli('input', 'save-preset', '--name', 'CLI Input Fixture')
preset_id = saved['preset']['id']
assert preset_id >= 1
assert 'CLI Input Fixture' in [entry['name'] for entry in cli('input', 'presets')['presets']]
renamed = cli('input', 'rename-preset', '--preset-id', preset_id, '--name', 'CLI Input Renamed')
assert renamed['preset']['name'] == 'CLI Input Renamed'
copy = cli('input', 'duplicate-preset', '--preset-id', preset_id, '--name', 'CLI Input Copy')
copy_id = copy['preset']['id']
assert copy_id > preset_id
assert cli('input', 'duplicate-preset', '--preset-id', preset_id,
           '--name', 'CLI Input Copy', code=1)['error'] == 'Input FX preset name already exists'
moved = cli('input', 'move-preset', '--preset-id', copy_id, '--direction', 'up')
assert moved['preset']['id'] == copy_id
first_id = cli('input', 'presets')['presets'][0]['id']
assert cli('input', 'move-preset', '--preset-id', first_id, '--direction', 'up',
           code=1)['error'] == 'Input FX preset is already first'
saved_order = [entry['backend'] for entry in sorted(saved['preset']['fxSlots'],
                                                   key=lambda entry: entry['slot'])]
assert cli('input', 'chain', 'D')['ok']
assert cli('input', 'apply-chain-preset', '--preset-id', preset_id)['ok']
recalled = slots()
assert [recalled[index]['backend'] for index in sorted(recalled)] == saved_order
assert cli('input', 'fx', '--slot', '0', '--enabled', 'off')['ok']
assert cli('input', 'apply-preset', '--preset-id', preset_id)['ok']
assert cli('input', 'delete-preset', '--preset-id', copy_id)['ok']
assert all(entry['id'] != copy_id for entry in cli('input', 'presets')['presets'])
assert cli('input', 'delete-preset', '--preset-id', preset_id)['ok']
assert cli('input', 'chain', '')['ok']

# Every command that carries an InputId is refused by the native owner for 1.
for args in (
        ('input', 'set', '--input-id', '1', '--trim', '0.5'),
        ('input', 'chain', '--input-id', '1', 'Q'),
        ('input', 'fx', '--input-id', '1', '--slot', '0', '--enabled', 'on'),
        ('input', 'save-preset', '--input-id', '1', '--name', 'Nope'),
        ('input', 'apply-preset', '--input-id', '1', '--preset-id', '1'),
        ('input', 'apply-chain-preset', '--input-id', '1', '--preset-id', '1'),
        ('input', 'rename-preset', '--input-id', '1', '--preset-id', '1', '--name', 'Nope'),
        ('input', 'duplicate-preset', '--input-id', '1', '--preset-id', '1', '--name', 'Nope'),
        ('input', 'move-preset', '--input-id', '1', '--preset-id', '1', '--direction', 'up'),
        ('input', 'delete-preset', '--input-id', '1', '--preset-id', '1')):
    assert cli(*args, code=1)['error'] == 'Unsupported input ID', args

# Shared order-only chain preset library: save, list, rename, duplicate, move,
# recall on input and loop, then delete. Same native command/state layer.
assert cli('input', 'chain', 'QD')['ok']
saved_chain = cli('chainpreset', 'save', '--name', 'CLI Chain Fixture')
chain_id = saved_chain['chainPreset']['id']
assert chain_id >= 1
assert 'CLI Chain Fixture' in [entry['name'] for entry in cli('chainpreset', 'list')['chainPresets']]
renamed_chain = cli('chainpreset', 'rename', '--preset-id', chain_id, '--name', 'CLI Chain Renamed')
assert renamed_chain['chainPreset']['name'] == 'CLI Chain Renamed'
copy_chain = cli('chainpreset', 'duplicate', '--preset-id', chain_id, '--name', 'CLI Chain Copy')
copy_chain_id = copy_chain['chainPreset']['id']
assert copy_chain_id > chain_id
assert cli('chainpreset', 'duplicate', '--preset-id', chain_id,
           '--name', 'CLI Chain Copy', code=1)['error'] == 'Chain preset name already exists'
assert cli('chainpreset', 'move', '--preset-id', copy_chain_id, '--direction', 'up')['ok']
assert cli('chainpreset', 'move', '--preset-id', copy_chain_id, '--direction', 'up',
           code=1)['error'] == 'Chain preset is already first'
assert cli('input', 'chain', 'D')['ok']
assert cli('chainpreset', 'apply', '--preset-id', chain_id)['ok']
recalled = slots()
assert [recalled[index]['backend'] for index in sorted(recalled)] == ['native:eq', 'native:delay']
assert cli('chainpreset', 'apply', '--preset-id', chain_id, '--track', '2')['ok']
assert cli('chain', '2', 'get')['signalChain'] == 'QD'
assert cli('chainpreset', 'delete', '--preset-id', copy_chain_id)['ok']
assert cli('chainpreset', 'delete', '--preset-id', chain_id)['ok']
assert cli('input', 'chain', '')['ok']

# The loop FX command family is untouched by the input group.
assert cli('chain', '20', 'get')['signalChain'] == loop_before
print('PASS external input CLI: strip/monitor, FX placements, preset library, shared chain presets, native rejection and loop isolation')
