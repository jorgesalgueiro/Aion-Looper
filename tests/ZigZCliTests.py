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
assert cli('zigz', '20', 'preset', '--preset', 'wide-drift')['applied']
assert cli('zigz', '20', 'on')['applied']
assert cli('zigz', '20', 'get')['zigZ']['values']['rate'] == .2
assert cli('zigz', '20', 'set', '--parameter', 'phase', '--value', '0.12345678901234566')['applied']
assert cli('zigz', '20', 'get')['zigZ']['values']['phase'] == .12345678901234566
assert cli('zigz', '20', 'reset')['applied']
assert cli('zigz', '20', 'get')['zigZ']['enabled']
assert cli('zigz', '20', 'toggle')['applied']
assert not cli('zigz', '20', 'get')['zigZ']['enabled']
print('PASS external zigZ CLI: preset/on/set/get/reset/toggle, exact receipts and precision')
