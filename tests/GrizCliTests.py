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
assert cli('griz', '20', 'preset', '--preset', 'vinyl-crackle')['applied']
assert cli('griz', '20', 'on')['applied']
assert cli('griz', '20', 'get')['griz']['values']['slewLimit'] == 5
assert cli('griz', '20', 'set', '--parameter', 'rate', '--value', '7.123456789012345')['applied']
assert cli('griz', '20', 'get')['griz']['values']['rate'] == 7.123456789012345
assert cli('griz', '20', 'reset')['applied']
assert cli('griz', '20', 'get')['griz']['enabled']
assert cli('griz', '20', 'toggle')['applied']
assert not cli('griz', '20', 'get')['griz']['enabled']
print('PASS external griz CLI: preset/on/set/get/reset/toggle, stored slew=5, exact receipts and precision')
