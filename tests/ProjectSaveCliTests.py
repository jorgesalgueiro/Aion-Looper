#!/usr/bin/env python3
"""Independent project persistence checks (stdlib only).

Usage:
  ProjectSaveCliTests.py ARCHIVE
  ProjectSaveCliTests.py --legacy-selftest

ARCHIVE validates the version-1 container, exactly 20 ordered track records,
UTF-8 names, SHA-256 hashes, state size, and float32 WAV headers/frame counts.
This is deliberately independent of the C++ writer; it does not start audio.

--legacy-selftest exercises the read-only `project inspect-legacy` inventory
with every legacy top-level section, empty/stopped/duplicate loops, mono/stereo
PCM16 audio, state/audio warnings, unknown keys, a missing loops key, and
bounded malformed/base64/oversized/type/header refusals. It also exercises the
standalone ARCHIVE validator's sampleRate type/range refusals. It validates the
local `project import-legacy` mapping: exact native parameters/controls, stable
loop IDs, PCM16-to-float32 audio, a self-validating version-1 archive, every
unported/unknown/unmapped refusal, and atomic failure that leaves no session,
archive, recent or recovery side effect.
"""
import base64
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
import xml.etree.ElementTree as ET


def fail(message):
    print('FAIL: ' + message, file=sys.stderr)
    raise SystemExit(1)


def check(condition, message):
    if not condition:
        fail(message)


CLIENT = Path(__file__).resolve().parent.parent / 'tools/aion.py'

EXPECTED_TOP_LEVEL_KEYS = (
    'version', 'projectName', 'bpm', 'fxMixTime', 'timeSig', 'bars',
    'syncEnabled', 'syncMode', 'dynamicSnapWindow', 'dynamicStartQuantize',
    'inputLatencyMs', 'autoPlayAfterRecord', 'autoRecordNext',
    'metronomeVolume', 'countIn', 'inputParams', 'inputChain',
    'inputEffectsState', 'inputActivePresets', 'masterVolume', 'masterFx',
    'masterMixVolume', 'inputTracks', 'drone', 'effects', 'customEffects',
    'tracker', 'keyMapping', 'loops', 'samplers', 'fxPresets',
    'globalPresets', 'effectPresets')

EXPECTED_UNPORTED = (
    'inputTracks', 'drone', 'samplers', 'tracker', 'keyMapping', 'masterFx',
    'inputChain', 'fxPresets', 'globalPresets', 'effectPresets',
    'customEffects')

MAX_LEGACY_WAV_BYTES = 48 * 1024 * 1024


def pcm16_wav(channels, frames=4, rate=44100):
    samples = b''.join(struct.pack('<h', ((index * 977) % 20000) - 10000)
                       for index in range(frames * channels))
    return (b'RIFF' + struct.pack('<I', 36 + len(samples)) + b'WAVE' + b'fmt ' +
            struct.pack('<I', 16) +
            struct.pack('<HHIIHH', 1, channels, rate, rate * channels * 2,
                        channels * 2, 16) +
            b'data' + struct.pack('<I', len(samples)) + samples)


def pcm16_wav_frames(channels, frames, rate=44100):
    """Build a large canonical PCM16 WAV without per-sample Python work."""
    samples = struct.pack('<h', 1000) * (frames * channels)
    return (b'RIFF' + struct.pack('<I', 36 + len(samples)) + b'WAVE' + b'fmt ' +
            struct.pack('<I', 16) +
            struct.pack('<HHIIHH', 1, channels, rate, rate * channels * 2,
                        channels * 2, 16) +
            b'data' + struct.pack('<I', len(samples)) + samples)


def legacy_document():
    return {
        'version': 'v0.76.16',
        'projectName': 'Legacy Fixture',
        'bpm': 120,
        'fxMixTime': '2s',
        'timeSig': {'num': 4, 'den': 4},
        'bars': 2,
        'syncEnabled': True,
        'syncMode': 'static',
        'dynamicSnapWindow': 0.1,
        'dynamicStartQuantize': True,
        'inputLatencyMs': 0,
        'autoPlayAfterRecord': True,
        'autoRecordNext': False,
        'metronomeVolume': 0.5,
        'countIn': {'visual': True, 'audio': True},
        'inputParams': {'gain': 1.0},
        'inputChain': 'Q',
        'inputEffectsState': {},
        'inputActivePresets': {},
        'masterVolume': 0.8,
        'masterFx': {'eq': {}, 'comp': {}},
        'masterMixVolume': 1.0,
        'inputTracks': [{'id': 0, 'name': 'Mic'}],
        'drone': {'instances': []},
        'effects': {},
        'customEffects': {'Evil': {'code': 'globalThis.__legacyExecuted = true'}},
        'tracker': {'playlist': [0], 'patterns': []},
        'keyMapping': {'kbd': ['1']},
        'loops': [
            {'id': 0, 'name': 'Mono', 'state': 'stopped',
             'audioWavBase64': base64.b64encode(pcm16_wav(1)).decode('ascii')},
            {'id': 1, 'name': 'Stereo', 'state': 'stopped',
             'audioWavBase64': base64.b64encode(pcm16_wav(2)).decode('ascii')},
            {'id': 2, 'name': 'Empty', 'state': 'empty', 'audioWavBase64': None},
            {'id': 3, 'name': 'EmptyString', 'state': 'empty', 'audioWavBase64': ''},
        ],
        'samplers': [{'id': 0, 'audioWavBase64': None}],
        'fxPresets': {},
        'globalPresets': {},
        'effectPresets': {},
    }


def legacy_cli(path):
    return subprocess.run(
        [sys.executable, str(CLIENT), 'project', 'inspect-legacy',
         '--path', str(path)],
        capture_output=True, text=True, timeout=60)


def expect_legacy_failure(directory, name, payload, needle):
    path = directory / name
    if isinstance(payload, bytes):
        path.write_bytes(payload)
    else:
        path.write_text(payload, encoding='utf-8')
    run = legacy_cli(path)
    check(run.returncode == 2,
          '%s: expected deterministic exit 2, got %r (%r)'
          % (name, run.returncode, run.stdout or run.stderr))
    check(not run.stdout, '%s: invalid input produced a success report' % name)
    try:
        reply = json.loads(run.stderr)
    except json.JSONDecodeError:
        fail('%s: failure is not JSON: %r' % (name, run.stderr[:200]))
    error = str(reply.get('error', ''))
    check(reply.get('ok') is False and needle in error,
          '%s: unexpected bounded reason %r' % (name, reply))
    check(len(error) <= 240, '%s: failure reason is not bounded' % name)


def legacy_import_cli(path, output, overwrite=False):
    command = [sys.executable, str(CLIENT), 'project', 'import-legacy',
               '--path', str(path), '--output', str(output)]
    if overwrite:
        command.append('--overwrite')
    return subprocess.run(command, capture_output=True, text=True, timeout=120)


def expect_import_failure(directory, name, document, needle, output=None):
    path = directory / name
    path.write_text(json.dumps(document), encoding='utf-8')
    destination = output or (directory / (name + '.aionp'))
    before = destination.read_bytes() if destination.exists() else None
    run = legacy_import_cli(path, destination)
    check(run.returncode == 2,
          '%s: expected deterministic exit 2, got %r (%r)'
          % (name, run.returncode, run.stdout or run.stderr))
    check(not run.stdout, '%s: refused import produced a success report' % name)
    if before is None:
        check(not destination.exists(), '%s: refused import created an archive' % name)
    else:
        check(destination.read_bytes() == before,
              '%s: refused import modified the destination' % name)
    try:
        reply = json.loads(run.stderr)
    except json.JSONDecodeError:
        fail('%s: refusal is not JSON: %r' % (name, run.stderr[:200]))
    error = str(reply.get('error', ''))
    check(reply.get('ok') is False and needle in error,
          '%s: unexpected refusal %r' % (name, reply))
    check(len(error) <= 240, '%s: refusal reason is not bounded' % name)
    return run


def sample_rate_document(rate):
    return {
        'version': 'v0.76.16',
        'projectName': 'Sample Rate Fixture',
        'bpm': 120,
        'loops': [{'id': 0, 'name': 'Rate', 'state': 'stopped',
                   'duration': 4 / rate,
                   'audioWavBase64': base64.b64encode(
                       pcm16_wav(1, rate=rate)).decode('ascii')}],
    }


def legacy_import_document():
    return {
        'version': 'v0.76.16',
        'projectName': 'Import Fixture',
        'bpm': 98.5,
        'timeSig': {'num': 7, 'den': 8},
        'bars': 4,
        'syncEnabled': True,
        'syncMode': 'static',
        'countIn': {'visual': True, 'audio': False},
        'metronomeVolume': 0.25,
        'masterMixVolume': 0.75,
        'autoPlayAfterRecord': False,
        'loops': [
            {'id': 0, 'name': 'Mono', 'state': 'stopped',
             'duration': 4 / 44100, 'volume': 0.5, 'muted': True, 'pan': 2,
             'playbackRate': 0.5, 'feedback': 0.25, 'startDelay': 0.5,
             'originalBpm': 98.5, 'dynamicRecorded': True,
             'audioWavBase64': base64.b64encode(pcm16_wav(1)).decode('ascii')},
            {'id': 18, 'name': 'Zero Tempo', 'state': 'stopped',
             'duration': 1 / 44100, 'originalBpm': 0,
             'audioWavBase64': base64.b64encode(
                 pcm16_wav(1, frames=1)).decode('ascii')},
            {'id': 19, 'name': 'Stereo', 'state': 'stopped',
             'duration': 4 / 44100,
             'audioWavBase64': base64.b64encode(pcm16_wav(2)).decode('ascii')},
        ],
    }


def legacy_state_scaffold_drift_selftest():
    """Fail clearly when the captured native scaffold drifts from the schema.

    The APVTS IDs and required native banks come from the current native source,
    not from a second hard-coded list, so adding or removing a parameter fails
    here before an imported archive reaches the native open transaction.
    """
    source = CLIENT.read_text(encoding='utf-8')
    assignment = re.search(r'^LEGACY_DEFAULT_STATE_B64 = \((.*?)\)\r?\n',
                           source, re.S | re.M)
    check(assignment is not None,
          'LEGACY_DEFAULT_STATE_B64 assignment is missing from tools/aion.py')
    encoded = ''.join(re.findall(r"'([A-Za-z0-9+/=]+)'", assignment.group(1)))
    check(bool(encoded), 'LEGACY_DEFAULT_STATE_B64 payload is empty')
    try:
        xml = gzip.decompress(base64.b64decode(encoded, validate=True))
        root = ET.fromstring(xml)
    except (OSError, ValueError, UnicodeDecodeError, ET.ParseError) as error:
        fail('LEGACY_DEFAULT_STATE_B64 is not native gzip/base64 XML: %s' % error)
    check(root.tag == 'AionState',
          'LEGACY_DEFAULT_STATE_B64 root is %r, not AionState' % root.tag)
    processor_path = CLIENT.parent.parent / 'source/plugin/Processor.cpp'
    try:
        processor = processor_path.read_text(encoding='utf-8')
    except OSError as error:
        fail('cannot read the native schema source: %s' % error)
    layout = re.search(
        r'parameters\(\*this, nullptr, "AionState", \{(.*?)\}\)',
        processor, re.S)
    check(layout is not None,
          'cannot locate the native APVTS layout in source/plugin/Processor.cpp')
    expected = re.findall(r'juce::ParameterID\{"([^"]+)"', layout.group(1))
    check(bool(expected), 'native APVTS layout names no parameters')
    ids = [node.get('id') for node in root.findall('PARAM')]
    duplicates = sorted({value for value in ids if ids.count(value) > 1})
    check(not duplicates,
          'LEGACY_DEFAULT_STATE_B64 drift: duplicate APVTS parameters: %s'
          % ', '.join(duplicates))
    missing = [value for value in expected if value not in ids]
    extra = [value for value in ids if value not in expected]
    check(not missing and not extra,
          'LEGACY_DEFAULT_STATE_B64 drift: missing=%r extra=%r; regenerate the '
          'captured native state scaffold' % (missing, extra))
    check(len(ids) == len(expected),
          'LEGACY_DEFAULT_STATE_B64 drift: %d PARAM nodes for %d current APVTS '
          'parameters' % (len(ids), len(expected)))
    banks = re.search(
        r'const char\* const requiredBanks\[\]=\{(.*?)\};', processor, re.S)
    check(banks is not None,
          'cannot locate required native banks in source/plugin/Processor.cpp')
    required = re.findall(r'"([^"]+)"', banks.group(1))
    check(bool(required), 'native required bank list is empty')
    allowed = set(required) | {'PARAM', 'MidiSettings'}
    unknown = sorted({child.tag for child in root if child.tag not in allowed})
    check(not unknown,
          'LEGACY_DEFAULT_STATE_B64 has unsupported sections: %s'
          % ', '.join(unknown))
    for bank in required:
        count = len(root.findall(bank))
        check(count == 1,
              'LEGACY_DEFAULT_STATE_B64 drift: required native bank %s appears '
              '%d times instead of exactly once' % (bank, count))
    check(len(root.findall('MidiSettings')) == 1,
          'LEGACY_DEFAULT_STATE_B64 drift: MidiSettings must appear exactly once')
    check(len(root.findall('PARAM')) == len(expected),
          'LEGACY_DEFAULT_STATE_B64 must contain every APVTS parameter exactly once')


def legacy_pool_constants_drift_selftest():
    """Keep the pre-import pool bound identical to the native LoopBank."""
    source = CLIENT.read_text(encoding='utf-8')
    values = {}
    for name in ('LEGACY_POOL_BLOCK_FRAMES', 'LEGACY_POOL_MAX_BLOCKS'):
        assignment = re.search(r'^%s\s*=\s*(\d+)\s*$' % name, source, re.M)
        check(assignment is not None,
              '%s assignment is missing from tools/aion.py' % name)
        values[name] = int(assignment.group(1))
    bank_path = CLIENT.parent.parent / 'source/core/LoopBank.h'
    try:
        bank = bank_path.read_text(encoding='utf-8')
    except OSError as error:
        fail('cannot read the native loop bank source: %s' % error)
    layout = re.search(
        r'trackCount\s*=\s*\d+\s*,\s*blockFrames\s*=\s*(\d+)\s*,'
        r'\s*maxBlocks\s*=\s*(\d+)', bank)
    check(layout is not None,
          'cannot locate the native LoopBank block pool in source/core/LoopBank.h')
    expected = {'LEGACY_POOL_BLOCK_FRAMES': int(layout.group(1)),
                'LEGACY_POOL_MAX_BLOCKS': int(layout.group(2))}
    for name in ('LEGACY_POOL_BLOCK_FRAMES', 'LEGACY_POOL_MAX_BLOCKS'):
        check(values[name] == expected[name],
              '%s drift: tools/aion.py has %d but LoopBank has %d; regenerate '
              'the legacy import pool constants'
              % (name, values[name], expected[name]))


def archive_sample_rate_negative_selftest(directory):
    """Refuse every malformed sampleRate before the standalone ARCHIVE checks."""
    manifest = {
        'format': 'aion-project',
        'formatVersion': 1,
        'state': 'state.bin',
        'projectName': 'Negative Sample Rate',
    }
    cases = (
        (7999, '7999'),
        (384001, '384001'),
        (44100.5, '44100.5'),
        (True, 'true'),
        ('48000', 'string 48000'),
        (None, 'null'),
    )
    for index, (value, label) in enumerate(cases):
        path = directory / ('bad-sample-rate-%d.aionp' % index)
        case = dict(manifest, sampleRate=value)
        with zipfile.ZipFile(path, 'w') as archive:
            archive.writestr('manifest.json', json.dumps(case))
            archive.writestr('state.bin', b'dummy state')
        run = subprocess.run(
            [sys.executable, str(Path(__file__).resolve()), str(path)],
            capture_output=True, text=True, timeout=60)
        check(run.returncode == 1,
              'sampleRate %s: expected exit 1, got %r (%r)'
              % (label, run.returncode, run.stdout or run.stderr))
        check('invalid sampleRate' in run.stderr,
              'sampleRate %s was not refused: %r' % (label, run.stderr))
        check('Traceback' not in run.stderr and 'Traceback' not in run.stdout,
              'sampleRate %s produced a traceback' % label)


def legacy_import_selftest(directory):
    legacy_state_scaffold_drift_selftest()
    legacy_pool_constants_drift_selftest()
    document = legacy_import_document()
    path = directory / 'import.alp'
    path.write_text(json.dumps(document), encoding='utf-8')
    destination = directory / 'import.aionp'
    run = legacy_import_cli(path, destination)
    check(run.returncode == 0,
          'supported legacy import failed: %r' % (run.stderr or run.stdout))
    reply = json.loads(run.stdout)
    check(reply.get('ok') is True and
          reply.get('command') == 'project import-legacy', 'import identity')
    check(reply.get('format') == 'aion-project' and
          reply.get('formatVersion') == 1, 'import archive format')
    check(reply.get('projectName') == 'Import Fixture', 'import project name')
    check(reply.get('sampleRate') == 44100, 'import sample rate')
    check([entry['id'] for entry in reply['loops']] == [0, 18, 19],
          'import stable loop IDs')
    check(destination.exists(), 'import did not create the archive')

    archive = zipfile.ZipFile(destination)
    names = set(archive.namelist())
    check(names == {'manifest.json', 'state.bin', 'audio/loop-00.wav',
                    'audio/loop-18.wav', 'audio/loop-19.wav'},
          'import archive entries: %r' % names)
    manifest = json.loads(archive.read('manifest.json'))
    check(manifest.get('format') == 'aion-project' and
          manifest.get('formatVersion') == 1, 'manifest identity')
    check(manifest.get('projectName') == 'Import Fixture', 'manifest name')
    check(manifest.get('sampleRate') == 44100, 'manifest sample rate')
    tracks = manifest['tracks']
    check(len(tracks) == 20 and [track['id'] for track in tracks] == list(range(20)),
          'manifest has exactly 20 ordered native IDs')
    mono = tracks[0]
    check(mono['name'] == 'Mono' and mono['length'] == 4 and
          mono['sourceChannels'] == 1, 'mono identity')
    for key, value in (('volume', 0.5), ('pan', 2.0), ('muted', True),
                       ('feedback', 0.25), ('playbackRate', 0.5),
                       ('startDelay', 0.5), ('dynamicRecorded', True),
                       ('originalBpm', 98.5), ('reverse', False)):
        check(mono.get(key) == value, 'mono control %s' % key)
    check(tracks[1]['name'] == '' and tracks[1]['length'] == 0 and
          'audio' not in tracks[1] and 'originalBpm' not in tracks[1],
          'empty native track defaults')
    zero_tempo = tracks[18]
    check(zero_tempo['name'] == 'Zero Tempo' and zero_tempo['length'] == 1,
          'zero-tempo loop identity')
    check(zero_tempo.get('originalBpm') == 98.5,
          'zero per-loop originalBpm falls back to the project tempo')
    stereo = tracks[19]
    check(stereo['name'] == 'Stereo' and stereo['length'] == 4 and
          stereo['sourceChannels'] == 2, 'stereo identity')
    check(stereo.get('feedback') == 0.8 and stereo.get('pan') == 5.0,
          'stereo loop control defaults')
    check(stereo.get('originalBpm') == 98.5,
          'missing per-loop originalBpm falls back to the project tempo')

    state = archive.read('state.bin')
    check(len(state) > 8 and struct.unpack_from('<I', state, 0)[0] == 0x21324356,
          'state binary magic')
    check(struct.unpack_from('<I', state, 4)[0] == len(state) - 9,
          'state binary length')
    root = ET.fromstring(state[8:-1])
    check(root.tag == 'AionState', 'state root')
    values = {node.get('id'): node.get('value')
              for node in root.findall('PARAM')}
    check(values == {
        'autoPlayAfterRecord': '0', 'countInAudio': '0', 'countInVisual': '1',
        'inputMonitor': '0', 'masterGain': '0.75', 'metronomeEnabled': '0',
        'metronomeVolume': '0.25', 'syncBars': '4', 'syncBpm': '98.5',
        'syncDen': '8', 'syncMode': '1', 'syncNum': '7'},
        'mapped native parameters: %r' % values)
    midi = root.find('MidiSettings')
    check(midi is not None and midi.get('enabled') == '0' and
          midi.get('version') == '13' and midi.get('eqTrack') == '0',
          'native MIDI identity')
    check(all(midi.get('binding%d' % index) == '0' for index in range(179)),
          'native MIDI mappings are empty')
    for bank in ('LoopEqualizers', 'LoopCompressors', 'LoopDrives',
                 'LoopSignalChains', 'AfxRegistry', 'LoopArps', 'LoopDelays',
                 'LoopReverbs', 'LoopDusks', 'LoopZigZs', 'LoopGriz'):
        check(len(root.findall(bank)) == 1, 'native bank %s' % bank)

    wav = archive.read('audio/loop-00.wav')
    check(wav[0:4] == b'RIFF' and wav[8:12] == b'WAVE' and
          struct.unpack_from('<I', wav, 4)[0] == len(wav) - 8,
          'float32 WAV RIFF identity')
    fmt = struct.unpack_from('<HHIIHH', wav, 20)
    check(fmt == (3, 1, 44100, 44100 * 4, 4, 32), 'float32 mono WAV header')
    check(wav[36:40] == b'fact' and
          struct.unpack_from('<I', wav, 44)[0] == 4 and
          struct.unpack_from('<I', wav, 52)[0] == 16,
          'float32 WAV fact/frame counts')
    pcm = struct.unpack('<4h', pcm16_wav(1)[44:52])
    expected = [struct.unpack('<I', struct.pack('<f', value / 32768.0))[0]
                for value in pcm]
    actual = list(struct.unpack('<4I', wav[56:]))
    check(actual == expected, 'PCM16 to float32 conversion')
    archive.close()
    original = path.read_bytes()
    check(path.read_bytes() == original, 'legacy source was modified')

    # Native inspect/open accept only an integer 8000..384000 sample rate. The
    # CLI must accept both boundaries and refuse the adjacent values before it
    # creates a destination or a temporary archive.
    for rate in (8000, 384000):
        source = directory / ('rate-%d.alp' % rate)
        source.write_text(json.dumps(sample_rate_document(rate)),
                          encoding='utf-8')
        target = directory / ('rate-%d.aionp' % rate)
        run = legacy_import_cli(source, target)
        check(run.returncode == 0,
              '%d Hz boundary import failed: %r' % (rate, run.stderr))
        reply = json.loads(run.stdout)
        check(reply.get('sampleRate') == rate,
              '%d Hz boundary import sample rate' % rate)
        inspected_rate = json.loads(legacy_cli(source).stdout)['mapping']
        check(inspected_rate.get('importable') is True and
              inspected_rate.get('sampleRate') == rate,
              '%d Hz boundary inspect mapping' % rate)
        with zipfile.ZipFile(target) as boundary:
            manifest = json.loads(boundary.read('manifest.json'))
            check(manifest.get('sampleRate') == rate,
                  '%d Hz boundary manifest sample rate' % rate)
            boundary_wav = boundary.read('audio/loop-00.wav')
        fmt = struct.unpack_from('<HHIIHH', boundary_wav, 20)
        check(fmt[2] == rate, '%d Hz boundary float32 WAV rate' % rate)

    for rate in (7999, 384001):
        target = directory / ('rate-%d-refused.aionp' % rate)
        expect_import_failure(directory, 'rate-%d-refused.alp' % rate,
                              sample_rate_document(rate),
                              'sampleRate is outside 8000..384000',
                              output=target)
        check(not target.exists(), '%d Hz refusal created an archive' % rate)
        check(not list(directory.glob('.aionp-import-*.tmp')),
              '%d Hz refusal left a temporary archive' % rate)
        source = directory / ('rate-%d-refused.alp' % rate)
        refused = json.loads(legacy_cli(source).stdout)['mapping']
        check(refused.get('importable') is False,
              '%d Hz inspect mapping is importable' % rate)
        check('sampleRate is outside 8000..384000'
              in refused.get('refusal', ''),
              '%d Hz inspect refusal reason' % rate)

    # The native LoopBank shares one 2048-block (4096-frame) pool across every
    # loop, so a document that passes each per-loop frame limit must still be
    # refused when the summed block count exceeds the pool. Exactly 2048 blocks
    # stay importable; 2050 blocks refuse before the destination directory or
    # temporary archive exists.
    def pool_document(frames):
        return {
            'version': 'v0.76.16',
            'projectName': 'Pool Fixture',
            'bpm': 120,
            'loops': [
                {'id': loop_id, 'name': 'Pool %d' % loop_id,
                 'state': 'stopped', 'duration': frames / 44100,
                 'audioWavBase64': base64.b64encode(
                     pcm16_wav_frames(1, frames)).decode('ascii')}
                for loop_id in (0, 1)],
        }

    accepted_frames = 1024 * 4096
    accepted_path = directory / 'pool-accepted.alp'
    accepted_path.write_text(json.dumps(pool_document(accepted_frames)),
                             encoding='utf-8')
    accepted_target = directory / 'pool-accepted.aionp'
    accepted_run = legacy_import_cli(accepted_path, accepted_target)
    check(accepted_run.returncode == 0,
          'exact 2048-block import failed: %r'
          % (accepted_run.stderr or accepted_run.stdout))
    check(zipfile.is_zipfile(accepted_target),
          'exact 2048-block import wrote no archive')

    refused_target = directory / 'pool-refused-dir' / 'pool-refused.aionp'
    expect_import_failure(directory, 'pool-refused.alp',
                          pool_document(accepted_frames + 1),
                          'total audio exceeds 2048 blocks',
                          output=refused_target)
    check(not refused_target.parent.exists(),
          'pool refusal created the destination directory')
    check(not list(directory.rglob('.aionp-import-*.tmp')),
          'pool refusal left a temporary archive')
    refused_mapping = json.loads(
        legacy_cli(directory / 'pool-refused.alp').stdout)['mapping']
    check(refused_mapping.get('importable') is False,
          '2050-block inspect mapping is importable')
    check('total audio exceeds 2048 blocks'
          in refused_mapping.get('refusal', ''),
          '2050-block inspect refusal reason')

    # The reference restore path is `originalBpm || projectBpm`: negative
    # values inside the field's bounded -999..999 range inherit the project
    # tempo, while values below the documented lower bound refuse the document.
    negative = legacy_import_document()
    negative['loops'][1]['originalBpm'] = -5
    negative_path = directory / 'negative-tempo.alp'
    negative_path.write_text(json.dumps(negative), encoding='utf-8')
    negative_target = directory / 'negative-tempo.aionp'
    negative_run = legacy_import_cli(negative_path, negative_target)
    check(negative_run.returncode == 0,
          'negative originalBpm import failed: %r'
          % (negative_run.stderr or negative_run.stdout))
    with zipfile.ZipFile(negative_target) as negative_archive:
        negative_manifest = json.loads(
            negative_archive.read('manifest.json'))
    check(negative_manifest['tracks'][18].get('originalBpm') == 98.5,
          'negative per-loop originalBpm does not fall back to the project tempo')
    negative_mapping = json.loads(legacy_cli(negative_path).stdout)['mapping']
    negative_controls = {entry['id']: entry['controls']
                         for entry in negative_mapping['loops']}
    check(negative_mapping.get('importable') is True and
          negative_controls[18].get('originalBpm') == 98.5,
          'inspect negative originalBpm fallback')

    below = legacy_import_document()
    below['loops'][1]['originalBpm'] = -1000
    expect_import_failure(directory, 'below-tempo-bound.alp', below,
                          'loop 1 originalBpm is outside -999..999')
    below_mapping = json.loads(
        legacy_cli(directory / 'below-tempo-bound.alp').stdout)['mapping']
    check(below_mapping.get('importable') is False and
          'loop 1 originalBpm is outside -999..999'
          in below_mapping.get('refusal', ''),
          'below-bound originalBpm inspect refusal')

    inert = legacy_import_document()
    inert['effects'] = {'reverb': {'mix': 0.5}}
    inert['inputEffectsState'] = {'reverb': False}
    inert['loops'][0]['effects'] = {'reverb': False}
    inert['loops'][0]['params'] = {'reverb': {'mix': 0.5}}
    inert_path = directory / 'inert-effects.alp'
    inert_path.write_text(json.dumps(inert), encoding='utf-8')
    inert_out = directory / 'inert-effects.aionp'
    inert_run = legacy_import_cli(inert_path, inert_out)
    check(inert_run.returncode == 0,
          'inactive effect catalogs were refused: %r' % inert_run.stderr)
    inert_reply = json.loads(inert_run.stdout)
    for field in ('effects', 'inputEffectsState', 'loop 0 params'):
        check(field in inert_reply['notImported'],
              'inactive field %s was not reported as not imported' % field)
    check(inert_out.exists(), 'inactive-effect import wrote no archive')

    inspected = json.loads(legacy_cli(path).stdout)
    mapping = inspected['mapping']
    check(mapping.get('importable') is True, 'inspect mapping is importable')
    check(mapping.get('projectName') == 'Import Fixture',
          'inspect mapped project name')
    check(mapping['loops'][0]['sourceChannels'] == 1 and
          mapping['loops'][0]['length'] == 4 and
          abs(mapping['loops'][0]['duration'] - 4 / 44100) < 1e-12,
          'inspect mapped loop audio identity')
    check(mapping.get('parameters') == {
        'inputMonitor': False, 'autoPlayAfterRecord': False, 'syncMode': 1,
        'syncBpm': 98.5, 'syncBars': 4, 'syncNum': 7, 'syncDen': 8,
        'countInVisual': True, 'countInAudio': False,
        'metronomeEnabled': False, 'metronomeVolume': 0.25,
        'masterGain': 0.75}, 'inspect exact parameters')
    check(mapping['loops'][0]['controls']['volume'] == 0.5,
          'inspect exact loop control')
    mapped_controls = {entry['id']: entry['controls']
                       for entry in mapping['loops']}
    check(mapped_controls[18]['originalBpm'] == 98.5 and
          mapped_controls[19]['originalBpm'] == 98.5,
          'inspect reports the reference tempo fallback')

    validated = subprocess.run([sys.executable, str(Path(__file__).resolve()),
                                str(destination)],
                               capture_output=True, text=True, timeout=120)
    check(validated.returncode == 0 and 'PASS project archive' in validated.stdout,
          'generated archive failed independent validation: %r'
          % (validated.stderr or validated.stdout))

    # Every unported section refuses atomically, naming that section.
    payloads = {
        'inputTracks': [{'id': 0, 'name': 'Mic'}],
        'drone': {'instances': [{'id': 0, 'name': 'Drone'}]},
        'samplers': [{'id': 0, 'name': 'Sampler'}],
        'tracker': {'patterns': [{'notes': [1]}]},
        'keyMapping': {'kbd': ['1']},
        'masterFx': {'eq': {'gain': 1}},
        'inputChain': 'Q',
        'fxPresets': {'preset': 1},
        'globalPresets': {'preset': 1},
        'effectPresets': {'preset': 1},
        'customEffects': {'Evil': {'code': 'globalThis.x = 1'}},
    }
    for key in EXPECTED_UNPORTED:
        fixture = legacy_import_document()
        fixture[key] = payloads[key]
        expect_import_failure(directory, 'unported-%s.alp' % key, fixture,
                              'unsupported section %r' % key)
        source = directory / ('unported-%s.alp' % key)
        check(source.exists(), 'unported fixture disappeared')

    unknown = legacy_import_document()
    unknown['futureKey'] = {'unknown': True}
    expect_import_failure(directory, 'unknown-top.alp', unknown,
                          "unsupported top-level field 'futureKey'")
    unknown_loop = legacy_import_document()
    unknown_loop['loops'][0]['futureLoopField'] = 1
    expect_import_failure(directory, 'unknown-loop.alp', unknown_loop,
                          "loop 0 has unsupported field 'futureLoopField'")
    for name, change, needle in (
            ('bpm-range', lambda d: d.update(bpm=1000), 'bpm is outside'),
            ('bars-range', lambda d: d.update(bars=0), 'bars is outside'),
            ('time-signature', lambda d: d['timeSig'].update(num=0),
             'timeSig.num is outside'),
            ('volume-range', lambda d: d['loops'][0].update(volume=3),
             'loop 0 volume is outside'),
            ('pan-range', lambda d: d['loops'][0].update(pan=-1),
             'loop 0 pan is outside'),
            ('start-delay', lambda d: d['loops'][0].update(startDelay=1.5),
             'loop 0 startDelay is outside'),
            ('duration', lambda d: d['loops'][0].update(duration=9),
             'loop 0 duration does not match'),
            ('stopped-empty', lambda d: d['loops'][0].update(state='empty'),
             'loop 0 is empty but has audio'),
            ('empty-audio', lambda d: d['loops'][1].update(state='empty'),
             'loop 1 is empty but has audio'),
            ('fx-mix-time', lambda d: d.update(fxMixTime='3s'),
             'fxMixTime is not mapped'),
            ('master-volume', lambda d: d.update(masterVolume=0.5),
             'masterVolume is not mapped'),
            ('input-effects', lambda d: d.update(inputEffectsState={'reverb': True}),
             'inputEffectsState effect'),
            ('effect-enabled', lambda d: d['loops'][0].update(
                effects={'reverb': True}), 'loop 0 effect'),
            ('signal-chain', lambda d: d['loops'][0].update(
                signalChain='Q'), 'loop 0 signalChain')):
        fixture = legacy_import_document()
        change(fixture)
        expect_import_failure(directory, name + '.alp', fixture, needle)
    duplicate = legacy_import_document()
    duplicate['loops'][1]['id'] = 0
    expect_import_failure(directory, 'duplicate-id.alp', duplicate,
                          'id 0 is duplicated')
    out_of_range = legacy_import_document()
    out_of_range['loops'][1]['id'] = 20
    expect_import_failure(directory, 'loop-id-range.alp', out_of_range,
                          'loop 1 id is outside')
    many = legacy_import_document()
    many['loops'] = [{'id': index, 'state': 'empty'} for index in range(21)]
    expect_import_failure(directory, 'too-many-loops.alp', many,
                          'native limit is 20')
    missing_audio = legacy_import_document()
    missing_audio['loops'][0].pop('audioWavBase64')
    expect_import_failure(directory, 'stopped-without-audio.alp', missing_audio,
                          'loop 0 is stopped without audio')
    mixed = legacy_import_document()
    mixed['loops'][1]['audioWavBase64'] = base64.b64encode(
        pcm16_wav(2, rate=48000)).decode('ascii')
    expect_import_failure(directory, 'sample-rate.alp', mixed,
                          'sample-rate mismatch')
    noncanonical = legacy_import_document()
    noncanonical['loops'][0]['audioWavBase64'] = '!!!!'
    expect_import_failure(directory, 'noncanonical.alp', noncanonical, 'base64')
    # A refused conversion preserves a pre-existing destination byte-for-byte.
    protected = directory / 'protected.aionp'
    protected.write_bytes(b'previous archive')
    refused = legacy_import_document()
    refused['loops'][0]['volume'] = 3
    expect_import_failure(directory, 'protected-source.alp', refused,
                          'loop 0 volume is outside', output=protected)
    check(protected.read_bytes() == b'previous archive',
          'refusal replaced an existing destination')
    # Successful import leaves the CLI/recovery namespace untouched.
    root = directory / 'cli-root'
    recovery = root / 'Aion-Looper' / 'Recovery' / 'recovery.aionp'
    recent = root / 'Aion-Looper' / 'project-recent.json'
    recovery.parent.mkdir(parents=True)
    recovery.write_bytes(b'recovery sentinel')
    recent.write_text('{"format":"aion-project-recent"}', encoding='utf-8')
    before = {entry: entry.read_bytes() for entry in (recovery, recent)}
    destination2 = directory / 'import2.aionp'
    env = dict(os.environ, AION_CLI_DIR=str(root))
    second = subprocess.run(
        [sys.executable, str(CLIENT), 'project', 'import-legacy',
         '--path', str(path), '--output', str(destination2)],
        env=env, capture_output=True, text=True, timeout=120)
    check(second.returncode == 0, 'import with CLI root failed: %r' % second.stderr)
    check({entry: entry.read_bytes() for entry in (recovery, recent)} == before,
          'import changed recent/recovery state')
    check(not (root / 'Aion-Looper' / 'cli').exists(),
          'local import performed instance discovery')
    # Existing destination requires explicit overwrite.
    target = directory / 'overwrite.aionp'
    target.write_bytes(b'old')
    expect_import_failure(directory, 'overwrite-source.alp',
                          legacy_import_document(), 'destination exists',
                          output=target)
    check(target.read_bytes() == b'old', 'existing destination was replaced')
    overwritten = legacy_import_cli(path, target, overwrite=True)
    check(overwritten.returncode == 0, 'authorized overwrite failed')
    check(zipfile.is_zipfile(target), 'authorized overwrite is not an archive')
    # inspect-legacy stays read-only on refused documents too.
    unsupported_path = directory / 'unported-inputTracks.alp'
    before = unsupported_path.read_bytes()
    report = json.loads(legacy_cli(unsupported_path).stdout)
    check(report['mapping']['importable'] is False, 'refused mapping is importable')
    check('inputTracks' in report['mapping']['refusal'],
          'refusal does not name the section')
    check(unsupported_path.read_bytes() == before, 'inspect modified the source')


def legacy_selftest():
    with tempfile.TemporaryDirectory(prefix='aion-legacy-') as temporary:
        directory = Path(temporary)
        sentinel = directory / 'custom-effect-executed.txt'
        document = legacy_document()
        document['customEffects']['Evil']['code'] = (
            "require('fs').writeFileSync(%r, 'executed')" % str(sentinel))
        document['futureKey'] = {'unknown': True}
        path = directory / 'fixture.alp'
        path.write_text(json.dumps(document), encoding='utf-8')
        before = path.read_bytes()
        entries_before = sorted(entry.name for entry in directory.iterdir())

        first = legacy_cli(path)
        check(first.returncode == 0, 'legacy inspect failed: %r'
              % (first.stderr or first.stdout))
        report = json.loads(first.stdout)
        second = legacy_cli(path)
        check(second.returncode == 0 and second.stdout == first.stdout,
              'legacy report is not deterministic')

        check(report.get('ok') is True, 'success report is not ok')
        check(report.get('command') == 'project inspect-legacy', 'command identity')
        check(report.get('format') == 'legacy-alp-json', 'format identity')
        check(report.get('readOnly') is True, 'report is not marked read-only')
        check(report.get('bytes') == len(before), 'byte count')
        check(report.get('projectName') == 'Legacy Fixture', 'project name')
        check(report.get('version') == 'v0.76.16', 'legacy version')

        keys = report['topLevelKeys']
        check(keys['recognized'] == list(EXPECTED_TOP_LEVEL_KEYS), 'recognized keys')
        check(keys['unknown'] == ['futureKey'], 'unknown keys')
        check(keys['absent'] == [], 'absent keys')
        check(keys['unsupported'] == list(EXPECTED_UNPORTED), 'unsupported key list')
        for key in EXPECTED_UNPORTED:
            section = report['unsupportedSections'].get(key)
            check(section and section.get('present') is True,
                  'unported section %s was dropped' % key)
            check(section.get('executed') is False,
                  'unported section %s is not marked unexecuted' % key)
        custom = report['unsupportedSections']['customEffects']
        check(custom.get('executed') is False, 'custom effects were executed')
        check(custom.get('names') == ['Evil'], 'custom effect inventory')
        check("require('fs')" not in first.stdout, 'custom effect source was echoed')
        check(not sentinel.exists(), 'custom effect code executed')

        check(report['loops']['count'] == 4, 'loop count')
        check(report['loops']['reported'] == 4, 'reported loop count')
        check(report['loops']['omitted'] == 0, 'omitted loop count')
        records = report['loops']['records']
        check([record['id'] for record in records] == [0, 1, 2, 3], 'loop ids')
        check([record['state'] for record in records] ==
              ['stopped', 'stopped', 'empty', 'empty'], 'loop states')
        check([record['hasAudio'] for record in records] ==
              [True, True, False, False], 'loop audio presence')
        mono = records[0]['audio']
        stereo = records[1]['audio']
        check(mono == {'valid': True, 'sampleRate': 44100, 'channels': 1,
                       'frames': 4, 'dataBytes': 8}, 'mono PCM16 WAV')
        check(stereo == {'valid': True, 'sampleRate': 44100, 'channels': 2,
                         'frames': 4, 'dataBytes': 16}, 'stereo PCM16 WAV')
        check(records[2]['audio'] is None and records[3]['audio'] is None,
              'empty loops carry no audio')
        check(report['audio'] == {'present': 2, 'valid': 2, 'mono': 1,
                                  'stereo': 1}, 'audio summary')
        check(report['warnings'] == [], 'unexpected warnings')
        check(path.read_bytes() == before, 'legacy document was modified')
        check(sorted(entry.name for entry in directory.iterdir()) == entries_before,
              'legacy inspect wrote a file')

        warnings_document = legacy_document()
        warnings_document['loops'] = [
            {'id': 5, 'name': 'Stopped', 'state': 'stopped'},
            {'id': 5, 'name': 'Empty', 'state': 'empty',
             'audioWavBase64': base64.b64encode(pcm16_wav(1)).decode('ascii')},
        ]
        warnings_path = directory / 'warnings.alp'
        warnings_path.write_text(json.dumps(warnings_document), encoding='utf-8')
        run = legacy_cli(warnings_path)
        check(run.returncode == 0, 'warning fixture rejected: %r'
              % (run.stderr or run.stdout))
        warning_report = json.loads(run.stdout)
        check(warning_report['loops']['duplicateIds'] == [5],
              'duplicate loop ids')
        check(warning_report['loops']['reported'] == 2,
              'duplicate loops were omitted')
        check(warning_report['warnings'] == [
            'loop 0 is stopped without audio',
            'loop 1 is empty but has audio'], 'state/audio warnings')

        minimal = directory / 'minimal.alp'
        minimal.write_text(json.dumps({'loops': []}), encoding='utf-8')
        run = legacy_cli(minimal)
        check(run.returncode == 0, 'minimal document rejected')
        minimal_report = json.loads(run.stdout)
        check(minimal_report['topLevelKeys']['recognized'] == ['loops'],
              'minimal recognized keys')
        for key in EXPECTED_UNPORTED:
            check(minimal_report['unsupportedSections'][key] ==
                  {'present': False, 'executed': False},
                  'absent unported section %s was not reported' % key)

        no_loops = directory / 'no-loops.alp'
        no_loops.write_text(json.dumps({'version': 'v0'}), encoding='utf-8')
        run = legacy_cli(no_loops)
        check(run.returncode == 0, 'missing loops key rejected')
        no_loops_report = json.loads(run.stdout)
        check(no_loops_report['loops']['count'] == 0 and
              no_loops_report['loops']['records'] == [],
              'missing loops key is not an empty inventory')

        unknown = directory / 'unknown.alp'
        unknown.write_text(json.dumps({'loops': [], 'zzz': 1}), encoding='utf-8')
        run = legacy_cli(unknown)
        check(run.returncode == 0, 'unknown key rejected')
        check(json.loads(run.stdout)['topLevelKeys']['unknown'] == ['zzz'],
              'unknown key was not reported')

        expect_legacy_failure(directory, 'malformed.alp', '{"loops": [',
                              'invalid JSON')
        expect_legacy_failure(directory, 'array.alp', '[]',
                              'not a JSON object')
        expect_legacy_failure(directory, 'loops.alp',
                              json.dumps({'loops': {}}), 'loops is not an array')
        expect_legacy_failure(directory, 'loops-null.alp',
                              json.dumps({'loops': None}), 'loops is not an array')
        expect_legacy_failure(directory, 'loop-object.alp',
                              json.dumps({'loops': [1]}),
                              'loop 0 is not an object')
        expect_legacy_failure(directory, 'loop-id.alp',
                              json.dumps({'loops': [{'id': '0'}]}),
                              'loop 0 id is not an integer')
        malformed_wav = (b'RIFF' + struct.pack('<I', 36) + b'WAVE' + b'fmt ' +
                         struct.pack('<I', 16))
        malformed_document = legacy_document()
        malformed_document['loops'] = [{
            'id': 0, 'state': 'stopped',
            'audioWavBase64': base64.b64encode(malformed_wav).decode('ascii')}]
        expect_legacy_failure(directory, 'wav-header.alp',
                              json.dumps(malformed_document),
                              'not a canonical PCM16 WAV')
        bad_base64 = legacy_document()
        bad_base64['loops'] = [{'id': 0, 'state': 'stopped',
                                'audioWavBase64': '!!!!'}]
        expect_legacy_failure(directory, 'bad-base64.alp',
                              json.dumps(bad_base64), 'base64')

        declared = MAX_LEGACY_WAV_BYTES + 2
        oversized = (b'RIFF' + struct.pack('<I', 36 + declared) + b'WAVE' +
                     b'fmt ' + struct.pack('<I', 16) +
                     struct.pack('<HHIIHH', 1, 1, 44100, 44100 * 2, 2, 16) +
                     b'data' + struct.pack('<I', declared))
        oversized_document = legacy_document()
        oversized_document['loops'] = [{
            'id': 0, 'state': 'stopped',
            'audioWavBase64': base64.b64encode(oversized).decode('ascii')}]
        expect_legacy_failure(directory, 'oversized-wav.alp',
                              json.dumps(oversized_document), 'exceeds')
        expect_legacy_failure(directory, 'not-utf8.alp', b'\xff\xfe\x00',
                              'not valid UTF-8')

        relative = legacy_cli('relative.alp')
        check(relative.returncode == 2 and 'must be absolute' in relative.stderr,
              'relative path accepted')
        wrong_suffix = directory / 'fixture.aionp'
        wrong_suffix.write_text('{}', encoding='utf-8')
        run = legacy_cli(wrong_suffix)
        check(run.returncode == 2 and 'must end in .alp' in run.stderr,
              'non-.alp path accepted')

        archive_sample_rate_negative_selftest(directory)
        legacy_import_selftest(directory)

    print('PASS legacy .alp read-only inventory: every top-level key, unported '
          'sections, missing/null loops, empty/stopped/duplicate warnings, '
          'mono/stereo PCM16 loops, unknown keys, deterministic reports, and '
          'bounded malformed/base64/oversized/type/header refusals')
    print('PASS legacy .alp exact mapping: mapped native parameters/audio/controls, '
          'float32 PCM conversion, reference project-tempo fallback for '
          'missing/zero/negative per-loop originalBpm with a documented -999 '
          'lower bound, accepted 8000/384000 Hz boundaries, refused 7999/384001 '
          'Hz audio and summed audio above the shared 2048-block native pool with '
          'importable=false and no destination/temporary archive, exact 2048-block '
          'acceptance, 20 stable IDs, self-validating .aionp archive, every '
          'unported/unknown/unmapped field, malformed/oversized audio and atomic '
          'refusal without live state or recent/recovery changes; captured native '
          'scaffold still matches every current APVTS parameter and required '
          'native bank exactly once; legacy pool constants still match the native '
          'LoopBank block size/capacity')
    print('PASS project archive sampleRate validator: refused 7999, 384001, '
          '44100.5, true, "48000" and null without a traceback')


def main():
    if sys.argv[1:] == ['--legacy-selftest']:
        legacy_selftest()
        return
    if len(sys.argv) != 2:
        fail('usage: ProjectSaveCliTests.py ARCHIVE | --legacy-selftest')
    path = sys.argv[1]
    try:
        archive = zipfile.ZipFile(path, 'r')
    except (OSError, zipfile.BadZipFile) as error:
        fail('not a readable ZIP: %s' % error)
    with archive:
        names = archive.namelist()
        if len(names) != len(set(names)):
            fail('duplicate ZIP entry names')
        if 'manifest.json' not in names or 'state.bin' not in names:
            fail('manifest/state entries missing')
        try:
            manifest = json.loads(archive.read('manifest.json').decode('utf-8'))
        except (UnicodeDecodeError, json.JSONDecodeError) as error:
            fail('manifest is not valid UTF-8 JSON: %s' % error)
        if manifest.get('format') != 'aion-project' or manifest.get('formatVersion') != 1:
            fail('unexpected project format/version')
        if manifest.get('state') != 'state.bin':
            fail('state filename mismatch')
        if not isinstance(manifest.get('projectName'), str):
            fail('projectName is not a string')
        # Match src/plugin/Processor.cpp: finite integral number in range; the
        # native writer serialises 48000.0, so integral floats are valid.
        sample_rate = manifest.get('sampleRate')
        if (not isinstance(sample_rate, (int, float))
                or isinstance(sample_rate, bool)
                or not 8000 <= sample_rate <= 384000
                or sample_rate != int(sample_rate)):
            fail('invalid sampleRate')
        frame = manifest.get('snapshotFrame')
        if not isinstance(frame, int) or frame < 0:
            fail('invalid snapshotFrame')
        tracks = manifest.get('tracks')
        if not isinstance(tracks, list) or len(tracks) != 20:
            fail('manifest must contain exactly 20 tracks')
        state = archive.read('state.bin')
        if not state or len(state) > 1024 * 1024:
            fail('state.bin is empty or exceeds 1 MiB')
        if hashlib.sha256(state).hexdigest() != manifest.get('stateSha256'):
            fail('state SHA-256 mismatch')
        audio_paths = set()
        for expected_id, track in enumerate(tracks):
            if track.get('id') != expected_id:
                fail('track order/ID mismatch at %d' % expected_id)
            name = track.get('name')
            if not isinstance(name, str) or len(name.encode('utf-8')) > 4096:
                fail('track %d name is not bounded UTF-8' % expected_id)
            if not isinstance(track.get('volume'), (int, float)):
                fail('track %d volume is not numeric' % expected_id)
            if not isinstance(track.get('pan'), (int, float)):
                fail('track %d pan is not numeric' % expected_id)
            if not isinstance(track.get('muted'), bool) or not isinstance(track.get('reverse'), bool):
                fail('track %d flags are not booleans' % expected_id)
            audio_path = track.get('audio')
            if audio_path is None:
                if int(track.get('length', 0)) != 0:
                    fail('empty track %d has a nonzero length' % expected_id)
                continue
            if not isinstance(audio_path, str) or audio_path in audio_paths:
                fail('duplicate or invalid audio path at %d' % expected_id)
            audio_paths.add(audio_path)
            if audio_path != 'audio/loop-%02d.wav' % expected_id:
                fail('audio path does not match track ID')
            try:
                wav = archive.read(audio_path)
            except KeyError:
                fail('missing audio entry %s' % audio_path)
            if len(wav) < 56 or wav[0:4] != b'RIFF' or wav[8:12] != b'WAVE':
                fail('%s is not a RIFF/WAVE file' % audio_path)
            if struct.unpack_from('<I', wav, 4)[0] != len(wav) - 8:
                fail('%s RIFF size mismatch' % audio_path)
            if wav[12:16] != b'fmt ' or struct.unpack_from('<I', wav, 16)[0] != 16:
                fail('%s missing canonical fmt chunk' % audio_path)
            fmt = struct.unpack_from('<HHIIHH', wav, 20)
            if fmt[0] != 3 or fmt[1] not in (1, 2) or fmt[2] != int(sample_rate) or fmt[5] != 32:
                fail('%s is not matching-rate float32 mono/stereo' % audio_path)
            if wav[36:40] != b'fact' or struct.unpack_from('<I', wav, 40)[0] != 4:
                fail('%s missing fact chunk' % audio_path)
            if wav[48:52] != b'data':
                fail('%s missing data chunk' % audio_path)
            data_size = struct.unpack_from('<I', wav, 52)[0]
            channels = fmt[1]
            frames = struct.unpack_from('<I', wav, 44)[0]
            if data_size != frames * channels * 4 or data_size != len(wav) - 56:
                fail('%s frame/channel/data size mismatch' % audio_path)
            if frames != int(track.get('length')):
                fail('%s frame count does not match manifest length' % audio_path)
            if int(track.get('sourceChannels')) != channels:
                fail('%s channel identity does not match manifest' % audio_path)
            if hashlib.sha256(wav).hexdigest() != track.get('audioSha256'):
                fail('%s SHA-256 mismatch' % audio_path)
        expected = {'manifest.json', 'state.bin'} | audio_paths
        if set(names) != expected:
            fail('unexpected ZIP entries: %r' % (set(names) - expected))
    print('PASS project archive: versioned manifest, 20 tracks, hashes and float32 WAVs')


if __name__ == '__main__':
    main()
