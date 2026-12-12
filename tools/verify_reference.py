"""Verify the pinned independent Ascii-Looper reference checkout.

CI checks this repository out beside the product sources. The manifest is the
authority: every listed original file must exist with its recorded SHA-256, and
the checkout commit must match the recorded pin. Extra files in the reference
checkout are permitted (upstream history/tests are not product inputs).

Recorded hashes describe the product copy, which keeps CRLF endings on Windows.
A checkout whose only difference is LF/CRLF text encoding is accepted so the
same pin verifies on Windows and Linux.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def git_head(reference):
    result = subprocess.run(
        ['git', '-C', str(reference), 'rev-parse', 'HEAD'],
        capture_output=True, text=True)
    if result.returncode:
        return None
    return result.stdout.strip()


def content_hashes(data):
    """Hashes of raw, LF and CRLF forms so Git checkout conversion is ignored."""
    lf = data.replace(b'\r\n', b'\n')
    forms = {data, lf, lf.replace(b'\n', b'\r\n')}
    return {hashlib.sha256(form).hexdigest() for form in forms}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT,
                        help='Product checkout containing the reference manifest')
    parser.add_argument('--expect-commit', default=None,
                        help='Require this exact reference commit instead of the manifest pin')
    args = parser.parse_args()
    root = args.root.resolve()
    manifest = json.loads((root / 'resources/reference-manifest.json').read_text(encoding='utf-8'))
    reference = root / manifest['source']
    expected_commit = args.expect_commit or manifest.get('commit')
    if not reference.is_dir():
        raise SystemExit(f'missing reference checkout: {reference}')
    head = git_head(reference)
    if head is None:
        raise SystemExit('reference checkout is not a Git repository')
    if expected_commit and head != expected_commit:
        raise SystemExit(f'reference commit {head} does not match pinned {expected_commit}')
    if manifest.get('commit') and args.expect_commit and manifest['commit'] != args.expect_commit:
        raise SystemExit('workflow pin and manifest commit disagree')
    for name, expected in sorted(manifest['files'].items()):
        path = reference / name
        if not path.is_file():
            raise SystemExit(f'missing pinned reference file: {name}')
        actual = content_hashes(path.read_bytes())
        if expected not in actual:
            raise SystemExit(f'pinned reference file changed: {name}')
    print(f'PASS: {len(manifest["files"])} original reference files at {head[:12]}')


if __name__ == '__main__':
    main()
