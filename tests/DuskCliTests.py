"""External CLI controls the actual running production processor."""
import json
from pathlib import Path
import subprocess
import sys
root, instance = sys.argv[1:3]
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
print('PASS external Dusk CLI: preset/on/set/get/reset/toggle, exact receipts and precision')
