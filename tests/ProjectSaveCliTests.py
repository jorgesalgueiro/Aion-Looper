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
bounded malformed/base64/oversized/type/header refusals.
"""
import base64
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile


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

    print('PASS legacy .alp read-only inventory: every top-level key, unported '
          'sections, missing/null loops, empty/stopped/duplicate warnings, '
          'mono/stereo PCM16 loops, unknown keys, deterministic reports, and '
          'bounded malformed/base64/oversized/type/header refusals')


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
        sample_rate = manifest.get('sampleRate')
        if not isinstance(sample_rate, (int, float)) or sample_rate <= 0:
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
