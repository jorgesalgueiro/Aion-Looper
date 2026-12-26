"""External CLI drives the production sampler FX chain and shared chain presets."""
import json
from pathlib import Path
import subprocess
import sys
import time

root, instance = sys.argv[1:3]
client = Path(__file__).resolve().parent.parent / 'tools/aion.py'


def run(*args):
    return subprocess.run(
        [sys.executable, str(client), '--root', root, '--instance', instance,
         *map(str, args)], capture_output=True, text=True, timeout=8)


def cli(*args):
    result = run(*args)
    assert result.returncode == 0, (args, result.returncode, result.stdout, result.stderr)
    return json.loads(result.stdout)


def rejected(*args, code=1):
    result = run(*args)
    assert result.returncode == code, (args, result.returncode, result.stdout, result.stderr)
    text = result.stdout if result.stdout.strip() else result.stderr
    assert text.strip(), (args, 'rejection must report JSON')
    payload = json.loads(text)
    assert payload.get('ok') is False, payload
    return payload


def chain():
    return cli('sampler', 'chain', '0', 'get')


def settled(predicate, label):
    deadline = time.monotonic() + 8
    current = None
    while time.monotonic() < deadline:
        current = chain()
        if current.get('ok') and not current.get('queued') and predicate(current):
            return current
        time.sleep(.02)
    raise AssertionError((label, current))


assert cli('sampler', 'chain', '0', 'reset')['ok']
settled(lambda value: value['signalChain'] == '', 'reset sampler chain')
assert cli('sampler', 'chain', '0', 'set', 'QCDB')['ok']
state = settled(lambda value: value['signalChain'] == 'QCDB', 'bounded chain order')
assert state['chain']['order'] == 'QCDB'

# Documented --on flag and numeric shared-panel preset examples.
assert cli('sampler', 'fx', '0', 'equalizer', '--on', '--preset', '1')['ok']
settled(lambda value: value['chain']['equalizer']['enabled']
        and value['chain']['equalizer']['preset'] == 1, 'equalizer --on --preset')
assert cli('sampler', 'fx', '0', 'reverse', '--on')['ok']
settled(lambda value: value['chain']['reverse'], 'chain reverse on')
assert cli('sampler', 'fx', '0', 'reverse', '--off')['ok']
settled(lambda value: not value['chain']['reverse'], 'chain reverse off')
assert cli('sampler', 'fx', '0', 'delay', '--on', '--preset', '1',
           '--repeat-mode', 'exact', '--repeat-count', '5')['ok']
# Exact repeat mode is additive and intentionally clears the legacy preset
# label while keeping the chosen preset's parameter values (preset 1 default).
settled(lambda value: value['chain']['delay']['enabled']
        and value['chain']['delay']['preset'] == 0
        and value['chain']['delay']['values'] == [0.375, 4.0, 3000.0, 0.4, 0.0, 0.8, 0.0]
        and value['chain']['delay']['repeatMode'] == 'exact'
        and value['chain']['delay']['repeatCount'] == 5,
        'delay prepared replacement adoption')
assert cli('sampler', 'fx', '0', 'reverb', '--on', '--preset', 'hall')['ok']
settled(lambda value: value['chain']['reverb']['enabled']
        and value['chain']['reverb']['preset'] == 5
        and value['chain']['reverb'].get('room') == 'hall',
        'reverb prepared replacement adoption')
# Named preset followed by manual values keeps a valid custom preset=0 state.
custom_reverb = [1.0, 0.4, 2.5, 1.8, 5300.0, 0.02]
assert cli('sampler', 'fx', '0', 'reverb', '--values', json.dumps(custom_reverb))['ok']
settled(lambda value: value['chain']['reverb']['enabled']
        and value['chain']['reverb']['preset'] == 0
        and value['chain']['reverb']['values'] == custom_reverb
        and value['chain']['reverb'].get('room') == 'hall',
        'reverb manual value edit after named preset')
# Named preset followed by reset clears both preset identities and restores defaults.
assert cli('sampler', 'fx', '0', 'reverb', '--on', '--preset', 'hall')['ok']
settled(lambda value: value['chain']['reverb']['enabled']
        and value['chain']['reverb']['preset'] == 5
        and value['chain']['reverb'].get('room') == 'hall',
        'reverb named preset reselection')
assert cli('sampler', 'fx', '0', 'reverb', '--reset')['ok']
settled(lambda value: value['chain']['reverb']['enabled']
        and value['chain']['reverb']['preset'] == 0
        and value['chain']['reverb']['values'] == [1.0, 0.15, 1.2, 1.8, 20000.0, 0.0]
        and value['chain']['reverb'].get('room') == 'studio',
        'reverb reset after named preset')

# Factory chain order only keeps retained effect settings.
assert cli('sampler', 'chain', '0', 'preset', 'Master Glue')['ok']
state = settled(lambda value: value['signalChain'] == 'QCG', 'factory chain preset')
assert state['chain']['equalizer']['enabled'] and state['chain']['equalizer']['preset'] == 1
assert cli('sampler', 'chain', '0', 'full', 'Init / Clean')['ok']
state = settled(lambda value: value['signalChain'] == 'QCATFODBVKZG', 'compatible full preset')
assert not state['chain']['equalizer']['enabled'] and not state['chain']['delay']['enabled']

# Shared user chain preset save/apply through the sampler target.
assert cli('sampler', 'chain', '0', 'set', 'QCG')['ok']
settled(lambda value: value['signalChain'] == 'QCG', 'chain before preset save')
saved = cli('chainpreset', 'save', '--name', 'Sampler QCG CLI', '--sampler', '0')
assert saved['ok'] and saved['chainPreset']['id'] >= 1
preset_id = saved['chainPreset']['id']
listed = cli('chainpreset', 'list')
assert any(entry['id'] == preset_id and entry['name'] == 'Sampler QCG CLI'
           for entry in listed['chainPresets']), listed
assert cli('sampler', 'chain', '0', 'reset')['ok']
settled(lambda value: value['signalChain'] == '', 'chain reset before preset recall')
assert cli('chainpreset', 'apply', '--preset-id', preset_id, '--sampler', '0')['ok']
settled(lambda value: value['signalChain'] == 'QCG', 'user chain preset by stable ID')

# Invalid parser input, native validation and unsupported presets reject atomically.
rejected('sampler', 'fx', '0', 'equalizer', '--on', '--preset', 'nope', code=2)
rejected('sampler', 'fx', '0', 'equalizer', '--on', '--preset', '999', code=1)
rejected('sampler', 'fx', '0', 'delay', '--on', '--preset', '1',
         '--repeat-mode', 'exact', '--repeat-count', '11', code=1)
rejected('sampler', 'chain', '0', 'set', 'QZ!', code=1)
rejected('sampler', 'chain', '0', 'preset', 'No Such Preset', code=1)
rejected('sampler', 'chain', '0', 'full', 'Electronic Pulse', code=1)
rejected('chainpreset', 'save', '--name', 'Bad Mix', '--sampler', '0', '--track', '2', code=2)
rejected('chainpreset', 'apply', '--preset-id', preset_id, '--sampler', '10', code=1)
state = settled(lambda value: value['signalChain'] == 'QCG', 'rejections preserve accepted chain')
assert cli('chainpreset', 'delete', '--preset-id', preset_id)['ok']
print('PASS external sampler CLI: documented chain/fx/preset commands, --on flag, integer presets, delay/reverb adoption, chain preset save/apply and rejections')
