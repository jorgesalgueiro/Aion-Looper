#!/usr/bin/env python3
"""Development CLI for the running Aion-Looper Standalone (Python stdlib only)."""
import argparse
import base64
import binascii
import contextlib
import json
import os
from pathlib import Path
import struct
import sys
import time
import uuid

MAX_REQUEST = 32768
MAX_REPLY = 2097152

# Legacy `.alp` documents are one JSON text file with base64 PCM16 per loop.
# Inventory is read-only and bounded: no project is opened, no audio is kept,
# and custom-effect source is never evaluated.
MAX_LEGACY_BYTES = 64 * 1024 * 1024
MAX_LEGACY_WAV_BYTES = 48 * 1024 * 1024
MAX_LEGACY_WAV_BASE64 = (MAX_LEGACY_WAV_BYTES // 3 + 1) * 4
MAX_LEGACY_NAME = 256
MAX_LEGACY_LOOPS = 20
LEGACY_TOP_LEVEL_KEYS = (
    'version', 'projectName', 'bpm', 'fxMixTime', 'timeSig', 'bars',
    'syncEnabled', 'syncMode', 'dynamicSnapWindow', 'dynamicStartQuantize',
    'inputLatencyMs', 'autoPlayAfterRecord', 'autoRecordNext',
    'metronomeVolume', 'countIn', 'inputParams', 'inputChain',
    'inputEffectsState', 'inputActivePresets', 'masterVolume', 'masterFx',
    'masterMixVolume', 'inputTracks', 'drone', 'effects', 'customEffects',
    'tracker', 'keyMapping', 'loops', 'samplers', 'fxPresets',
    'globalPresets', 'effectPresets')
LEGACY_UNPORTED_SECTIONS = (
    'inputTracks', 'drone', 'samplers', 'tracker', 'keyMapping', 'masterFx',
    'inputChain', 'fxPresets', 'globalPresets', 'effectPresets',
    'customEffects')

def _legacy_error(reason):
    raise ValueError('legacy .alp: ' + reason)

def _legacy_text(value, limit=MAX_LEGACY_NAME):
    if not isinstance(value, str):
        return None, False
    return (value, False) if len(value) <= limit else (value[:limit], True)

def _legacy_section(value):
    if isinstance(value, list):
        return {'present': True, 'type': 'array', 'count': len(value)}
    if isinstance(value, dict):
        return {'present': True, 'type': 'object', 'count': len(value)}
    if value is None:
        return {'present': True, 'type': 'null'}
    if isinstance(value, bool):
        return {'present': True, 'type': 'boolean'}
    if isinstance(value, str):
        return {'present': True, 'type': 'string'}
    if isinstance(value, (int, float)):
        return {'present': True, 'type': 'number'}
    return {'present': True, 'type': 'unknown'}

def _legacy_wav(encoded, index):
    """Validate the reference PCM16 RIFF writer's exact canonical layout."""
    if not isinstance(encoded, str):
        _legacy_error('loop %d audio is not a base64 string' % index)
    if len(encoded) > MAX_LEGACY_WAV_BASE64:
        _legacy_error('loop %d audio exceeds %d bytes' % (index, MAX_LEGACY_WAV_BYTES))
    try:
        data = base64.b64decode(encoded, validate=True)
    except (binascii.Error, ValueError):
        _legacy_error('loop %d audio is invalid base64' % index)
    if len(data) > MAX_LEGACY_WAV_BYTES:
        _legacy_error('loop %d audio exceeds %d bytes' % (index, MAX_LEGACY_WAV_BYTES))
    if len(data) < 44 or data[0:4] != b'RIFF' or data[8:12] != b'WAVE' \
            or data[12:16] != b'fmt ' or struct.unpack_from('<I', data, 16)[0] != 16:
        _legacy_error('loop %d audio is not a canonical PCM16 WAV' % index)
    audio_format, channels, rate, byte_rate, block_align, bits = struct.unpack_from('<HHIIHH', data, 20)
    if audio_format != 1 or channels not in (1, 2) or bits != 16:
        _legacy_error('loop %d audio is not PCM16 mono/stereo' % index)
    if rate <= 0 or block_align != channels * 2 or byte_rate != rate * channels * 2:
        _legacy_error('loop %d audio has an inconsistent WAV header' % index)
    if data[36:40] != b'data':
        _legacy_error('loop %d audio is not a canonical PCM16 WAV' % index)
    declared = struct.unpack_from('<I', data, 40)[0]
    if declared > MAX_LEGACY_WAV_BYTES:
        _legacy_error('loop %d audio exceeds %d bytes' % (index, MAX_LEGACY_WAV_BYTES))
    if struct.unpack_from('<I', data, 4)[0] != len(data) - 8 or declared != len(data) - 44:
        _legacy_error('loop %d audio length does not match its WAV header' % index)
    if declared == 0:
        _legacy_error('loop %d audio is empty' % index)
    frames = declared // block_align
    if frames * block_align != declared:
        _legacy_error('loop %d audio has a partial frame' % index)
    return {'valid': True, 'sampleRate': rate, 'channels': channels,
            'frames': frames, 'dataBytes': declared}

def inspect_legacy(path_text):
    """Read-only inventory of one legacy `.alp` JSON project."""
    path = Path(path_text).expanduser()
    if not path.is_absolute():
        raise ValueError('project inspect-legacy --path must be absolute')
    if path.suffix.lower() != '.alp':
        raise ValueError('project inspect-legacy --path must end in .alp')
    try:
        with path.open('rb') as stream:
            raw = stream.read(MAX_LEGACY_BYTES + 1)
    except OSError:
        raise ValueError('legacy .alp: file is not readable')
    if len(raw) > MAX_LEGACY_BYTES:
        raise ValueError('legacy .alp: document exceeds %d bytes' % MAX_LEGACY_BYTES)
    try:
        text = raw.decode('utf-8')
    except UnicodeDecodeError:
        raise ValueError('legacy .alp: document is not valid UTF-8')
    try:
        data = strict_json(text)
    except ValueError as error:
        raise ValueError('legacy .alp: invalid JSON (%s)' % str(error)[:120])
    if not isinstance(data, dict):
        raise ValueError('legacy .alp: document is not a JSON object')

    recognized = [key for key in LEGACY_TOP_LEVEL_KEYS if key in data]
    unknown = sorted(key for key in data if key not in LEGACY_TOP_LEVEL_KEYS)
    absent = [key for key in LEGACY_TOP_LEVEL_KEYS if key not in data]
    unsupported = {}
    for key in LEGACY_UNPORTED_SECTIONS:
        value = data.get(key)
        entry = _legacy_section(value) if key in data else {'present': False}
        entry['executed'] = False  # Unported state/source is never run or imported.
        if key == 'customEffects' and isinstance(value, dict):
            names = sorted(name[:64] for name in value if isinstance(name, str))
            entry['names'] = names[:MAX_LEGACY_LOOPS]
            entry['namesTruncated'] = len(names) > MAX_LEGACY_LOOPS
        unsupported[key] = entry

    warnings = []
    if 'loops' not in data:
        loops_value = []
    else:
        loops_value = data['loops']
        if not isinstance(loops_value, list):
            raise ValueError('legacy .alp: loops is not an array')
    records = []
    seen_ids = set()
    duplicate_ids = []
    for index, entry in enumerate(loops_value):
        if index >= MAX_LEGACY_LOOPS:
            break
        if not isinstance(entry, dict):
            raise ValueError('legacy .alp: loop %d is not an object' % index)
        loop_id = entry.get('id')
        if type(loop_id) is not int:
            raise ValueError('legacy .alp: loop %d id is not an integer' % index)
        if loop_id in seen_ids:
            duplicate_ids.append(loop_id)
        seen_ids.add(loop_id)
        name, name_truncated = _legacy_text(entry.get('name'))
        state = entry.get('state') if isinstance(entry.get('state'), str) else None
        encoded = entry.get('audioWavBase64')
        if encoded is None or encoded == '':
            has_audio, audio = False, None
        elif isinstance(encoded, str):
            has_audio, audio = True, _legacy_wav(encoded, index)
        else:
            _legacy_error('loop %d audio is not a base64 string' % index)
        if state == 'stopped' and not has_audio:
            warnings.append('loop %d is stopped without audio' % index)
        elif state == 'empty' and has_audio:
            warnings.append('loop %d is empty but has audio' % index)
        records.append({'id': loop_id, 'name': name, 'nameTruncated': name_truncated,
                        'state': state, 'hasAudio': has_audio, 'audio': audio})

    audio_records = [record['audio'] for record in records if record['audio']]
    project_name, _ = _legacy_text(data.get('projectName'))
    version, _ = _legacy_text(data.get('version'))
    return {
        'ok': True,
        'command': 'project inspect-legacy',
        'format': 'legacy-alp-json',
        'readOnly': True,
        'path': str(path),
        'bytes': len(raw),
        'version': version,
        'projectName': project_name,
        'topLevelKeys': {
            'recognized': recognized,
            'unknown': unknown,
            'absent': absent,
            'unsupported': list(unsupported),
        },
        'unsupportedSections': unsupported,
        'loops': {
            'count': len(loops_value),
            'reported': len(records),
            'omitted': max(0, len(loops_value) - len(records)),
            'duplicateIds': duplicate_ids,
            'records': records,
        },
        'audio': {
            'present': len(audio_records),
            'valid': len(audio_records),
            'mono': sum(1 for item in audio_records if item['channels'] == 1),
            'stereo': sum(1 for item in audio_records if item['channels'] == 2),
        },
        'warnings': warnings,
    }

def strict_json(text):
    def invalid(value):
        raise ValueError('Non-finite JSON number: ' + value)
    return json.loads(text, parse_constant=invalid)

def default_root():
    if os.environ.get('AION_CLI_DIR'):
        root = Path(os.environ['AION_CLI_DIR'])
        if not root.is_absolute():
            raise ValueError('AION_CLI_DIR must be an absolute directory')
        return root
    if sys.platform == 'win32':
        base = Path(os.environ['APPDATA'])
    elif sys.platform == 'darwin':
        base = Path.home() / 'Library/Application Support'
    else:
        base = Path(os.environ.get('XDG_CONFIG_HOME', str(Path.home() / '.config')))
        if not base.is_absolute():
            raise ValueError('XDG_CONFIG_HOME must be an absolute directory')
    return base / 'Aion-Looper/cli'

def instances(root):
    found = []
    for path in sorted(root.glob('*/endpoint.json')):
        try:
            with path.open('rb') as stream:
                data = stream.read(2049)
            if len(data) > 2048:
                continue
            info = strict_json(data)
        except (OSError, ValueError):
            # Another app may close during discovery, or leave an incomplete
            # descriptor after a crash. Keep other valid instances discoverable.
            continue
        if (isinstance(info, dict) and type(info.get('protocol')) is int
                and info['protocol'] == 1 and info.get('instance') == path.parent.name
                and isinstance(info.get('token'), str) and info['token']):
            found.append((path.parent, info))
    return found

@contextlib.contextmanager
def client_lock(directory, timeout=5):
    # Kernel-owned locks are released on process death; no stale lock-directory
    # recovery or deletion of another client's ownership is needed.
    path = directory / 'client.lock'
    with path.open('a+b') as stream:
        stream.seek(0, 2)
        if stream.tell() == 0:
            stream.write(b'\0')
            stream.flush()
        deadline = time.monotonic() + timeout
        while True:
            try:
                stream.seek(0)
                if os.name == 'nt':
                    import msvcrt
                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise RuntimeError('CLI mailbox busy; no command was submitted')
                time.sleep(.01)
        try:
            yield
        finally:
            stream.seek(0)
            if os.name == 'nt':
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(stream, fcntl.LOCK_UN)

def invoke(endpoint, request, timeout=5):
    directory, info = endpoint
    with client_lock(directory):
        nonce = uuid.uuid4().hex
        packet = {'protocol': 1, 'token': info['token'], 'id': nonce,
                  'expiresAt': int(time.time() * 1000) + 4000, 'request': request}
        data = json.dumps(packet, ensure_ascii=False, allow_nan=False).encode('utf-8')
        if len(data) > MAX_REQUEST:
            raise ValueError('CLI request exceeds 32768 bytes; no command was submitted')
        temporary = directory / ('request-' + nonce + '.tmp')
        try:
            with temporary.open('xb') as stream:
                stream.write(data)
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, directory / 'request.json')
        finally:
            temporary.unlink(missing_ok=True)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                with (directory / 'response.json').open('rb') as stream:
                    data = stream.read(MAX_REPLY + 1)
                if len(data) > MAX_REPLY:
                    raise RuntimeError('CLI reply exceeds byte limit')
                response = strict_json(data)
                if response.get('id') == nonce:
                    result = response.get('result')
                    if (type(response.get('protocol')) is not int or response['protocol'] != 1
                            or not isinstance(result, dict) or type(result.get('ok')) is not bool):
                        raise RuntimeError('Invalid CLI reply schema')
                    return result
            except (FileNotFoundError, PermissionError):
                pass
            time.sleep(.01)
        raise RuntimeError('CLI reply timed out; command may have executed. Inspect state before retrying')

def track(value):
    number = int(value)
    if not 1 <= number <= 20:
        raise argparse.ArgumentTypeError('Track must be 1..20')
    return number - 1

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path)
    parser.add_argument('--instance', help='Instance ID from the instances command')
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('instances')
    commands.add_parser('status')
    parameter = commands.add_parser('parameter')
    parameter.add_argument('id'); parameter.add_argument('value', type=strict_json)
    commands.add_parser('tap', help='Tap native tempo: one tap per invocation; the running app timestamps it')
    loop = commands.add_parser('loop')
    loop.add_argument('action'); loop.add_argument('track', type=track, nargs='?', default=0)
    loop.add_argument('value', type=strict_json, nargs='?', default=0)
    rename = commands.add_parser('rename')
    rename.add_argument('track', type=track); rename.add_argument('name')
    eq = commands.add_parser('eq', help='Per-loop equalizer on the running audio engine')
    eq.add_argument('track', type=track)
    eq.add_argument('action', choices=('get', 'curve', 'on', 'off', 'toggle', 'reset', 'preset', 'set', 'width'))
    eq.add_argument('--preset', help='Original preset name, e.g. Radio')
    eq.add_argument('--values', type=strict_json, help='Parameter object, e.g. {"p1Freq":1000,"p1Gain":3}')
    eq.add_argument('--band', type=int, choices=range(1, 7), help='Peak band 1..6 for width')
    eq.add_argument('--edge', type=float, help='Bandwidth edge frequency in Hz for width')
    comp = commands.add_parser('comp', help='Per-loop compressor on the running audio engine')
    comp.add_argument('track', type=track)
    comp.add_argument('action', choices=('get', 'curve', 'on', 'off', 'toggle', 'reset', 'preset', 'set'))
    comp.add_argument('--preset', help='Original preset name, e.g. vocals')
    comp.add_argument('--values', type=strict_json, help='Parameter object, e.g. {"threshold":-24,"mix":0.5}')
    for name in ('distortion', 'overdrive', 'fuzz'):
        drive = commands.add_parser(name, help='Per-loop native ' + name)
        drive.add_argument('track', type=track)
        drive.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'reset', 'preset', 'set'))
        drive.add_argument('--preset', help='Original preset name')
        drive.add_argument('--values', type=strict_json, help='Original parameter object')
    arp = commands.add_parser('arp', help='Per-loop Arp Delay on the running audio engine')
    arp.add_argument('track', type=track)
    arp.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'preset', 'set', 'voice'))
    arp.add_argument('--voicing', choices=('original', 'loose'), help='Original or organic loose voicing')
    arp.add_argument('--preset', help='Original preset name, e.g. sync-trip')
    arp.add_argument('--parameter', help='Original control name, e.g. repetitions or panDepth')
    arp.add_argument('--value', type=strict_json, help='Numeric control value')
    delay = commands.add_parser('delay', help='Per-loop Delay on the running audio engine')
    delay.add_argument('track', type=track)
    delay.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'reset', 'preset', 'set', 'repeats'))
    delay.add_argument('--preset', help='Original Delay preset name')
    delay.add_argument('--parameter', help='Original control name, e.g. time or repetitions')
    delay.add_argument('--value', type=strict_json, help='Numeric control value')
    delay.add_argument('--mode', choices=('feedback', 'exact'), help='Repeat mode')
    delay.add_argument('--count', type=int, help='Exact repeat count, 1–10; retained in Feedback mode')
    reverb = commands.add_parser('reverb', help='Per-loop convolution reverb on the running audio engine')
    reverb.add_argument('track', type=track)
    reverb.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'reset', 'preset', 'set', 'room', 'engine'))
    reverb.add_argument('--engine', choices=('convolution', 'machine'), help='Select engine or disambiguate a preset family')
    reverb.add_argument('--preset', help='Original reverb preset name, e.g. hall')
    reverb.add_argument('--room', help='Original room name, e.g. cathedral')
    reverb.add_argument('--parameter', help='Original control name, e.g. mix or duration')
    reverb.add_argument('--value', type=strict_json, help='Numeric control value')
    dusk = commands.add_parser('dusk', help='Per-loop Dusk on the running audio engine')
    dusk.add_argument('track', type=track)
    dusk.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'reset', 'preset', 'set'))
    dusk.add_argument('--preset', help='Dusk preset, e.g. ghost-choir')
    dusk.add_argument('--parameter', choices=('time', 'grainMix', 'grainSize', 'haunt', 'shimmer', 'verbMix', 'panSpeed', 'panDepth'))
    dusk.add_argument('--value', type=strict_json, help='Numeric control value')
    zigz = commands.add_parser('zigz', help='Per-loop zigZ PAN on the running audio engine')
    zigz.add_argument('track', type=track)
    zigz.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'reset', 'preset', 'set'))
    zigz.add_argument('--preset', help='zigZ preset, e.g. wide-drift')
    zigz.add_argument('--parameter', choices=('rate', 'depth', 'phase'))
    zigz.add_argument('--value', type=strict_json, help='Numeric control value')
    griz = commands.add_parser('griz', help='Per-loop Gristleizer on the running audio engine')
    griz.add_argument('track', type=track)
    griz.add_argument('action', choices=('get', 'on', 'off', 'toggle', 'reset', 'preset', 'set'))
    griz.add_argument('--preset', help='Griz preset, e.g. vinyl-crackle')
    griz.add_argument('--parameter', choices=('rate', 'wave', 'depth', 'bias', 'drive', 'vcfMode', 'makeup', 'slewLimit', 'mix'))
    griz.add_argument('--value', type=strict_json, help='Numeric control value')
    chain = commands.add_parser('chain', help='Per-loop effect order on the running audio engine (Q/C/A/T/O/F/D/B preview)')
    chain.add_argument('track', type=track)
    chain.add_argument('action', choices=('get', 'set', 'reset', 'presets', 'preset'))
    chain.add_argument('order', nargs='?', help='Original effect codes, e.g. CQ or QCATFODBVKZG')
    chain.add_argument('--name', help='Factory chain preset name, e.g. "Master Glue"')
    full_preset = commands.add_parser('fullpreset', help='Factory loop FULL PRESET: list, get the current target state, or apply an available entry')
    full_preset.add_argument('track', type=track)
    full_preset.add_argument('action', choices=('list', 'apply', 'get'))
    full_preset.add_argument('--name', help='Factory full preset name, e.g. "Voice (Lead)"')
    afx = commands.add_parser('afx', help='File-defined effects (.afx) through the shared native owner')
    afx.add_argument('action', choices=('import', 'status', 'set', 'cancel'))
    afx.add_argument('path', nargs='?', help='Path to the .afx document for import')
    afx.add_argument('--id', help='Stable imported effect identity for set')
    afx.add_argument('--track', type=track, help='Exact loop 1..20 for a per-loop value edit')
    afx.add_argument('--gain', type=float, help='New gain control value for set')
    afx.add_argument('--pan', type=float, help='New pan control value for set')
    afx.add_argument('--cutoff', type=float, help='New low-pass cutoff in Hz for set')
    afx.add_argument('--resonance', type=float, help='New low-pass resonance (Q) for set')
    afx.add_argument('--on', dest='afx_enabled', action='store_true', default=None, help='Enable the target loop')
    afx.add_argument('--off', dest='afx_enabled', action='store_false', help='Disable the target loop')
    midi = commands.add_parser('midi')
    midi.add_argument('action'); midi.add_argument('--data', type=strict_json, default={})
    for name in ('metronome', 'release-stutter', 'cancel-export'):
        commands.add_parser(name)
    export = commands.add_parser('export')
    export.add_argument('track', type=track); export.add_argument('filename')
    export.add_argument('--format', choices=('pcm16', 'float32'), default='pcm16',
                        help='WAV sample encoding: PCM16 (default) or 32-bit IEEE float')
    load = commands.add_parser('load', help='Load a PCM16/PCM24/32-bit float mono/stereo RIFF/WAVE file into an empty loop')
    load.add_argument('track', type=track); load.add_argument('path')
    project = commands.add_parser('project',
        help='Save, inspect, open, reopen or recover a versioned .aionp archive')
    project_commands = project.add_subparsers(dest='project_action', required=True)
    project_save = project_commands.add_parser('save', help='Save the current session as a versioned .aionp archive')
    project_save.add_argument('--path', required=True, help='Absolute .aionp destination path')
    project_save.add_argument('--overwrite', action='store_true', help='Authorize replacing an existing destination')
    project_save.add_argument('--name', default=None,
                              help='Project name stored in the manifest; omit to keep the current native project name')
    project_name = project_commands.add_parser('name', help='Set the shared native project name without saving')
    project_name.add_argument('--name', required=True,
                              help='Project name metadata; an explicit empty string clears it')
    project_inspect = project_commands.add_parser('inspect', help='Validate a saved .aionp archive without restoring it')
    project_inspect.add_argument('--path', required=True, help='Absolute .aionp archive path')
    project_open = project_commands.add_parser('open', help='Open an .aionp archive into an empty idle session, or explicitly replace a fully idle stopped session at the exact current sample rate')
    project_open.add_argument('--path', required=True, help='Absolute .aionp archive path')
    project_open.add_argument('--replace', action='store_true',
                              help='Explicitly replace an entirely idle stopped session (never playing/queued/recording/finalizing)')
    project_reopen = project_commands.add_parser('reopen',
        help='Reopen the last successfully saved or opened .aionp without browsing')
    project_reopen.add_argument('--replace', action='store_true',
        help='Explicitly replace an entirely idle stopped session; without it a nonempty session is refused')
    project_recover = project_commands.add_parser('recover',
        help='Open the validated native autosave recovery archive; never auto-loads at startup')
    project_recover.add_argument('--replace', action='store_true',
        help='Explicitly replace an entirely idle stopped session; without it a nonempty session is refused')
    project_commands.add_parser('cancel', help='Cancel the active project save, inspect, open or chooser')
    project_commands.add_parser('status', help='Report the native project save/inspect/open state')
    project_commands.add_parser('forget',
        help='Forget the most recent saved/opened .aionp pointer without touching the archive or session')
    project_legacy = project_commands.add_parser('inspect-legacy',
        help='Report recognized and unported fields of a legacy .alp document without importing it')
    project_legacy.add_argument('--path', required=True, help='Absolute legacy .alp JSON document path')
    raw = commands.add_parser('request', help='Any existing native JSON operation, with unchanged native field conventions')
    raw.add_argument('json', type=strict_json)
    args = parser.parse_args(argv)
    if args.command == 'project' and args.project_action == 'inspect-legacy':
        # Local read-only inventory: no running instance, native request,
        # project transaction or recovery/recent state is involved.
        return inspect_legacy(args.path)
    if args.root is None:
        args.root = default_root()
    found = instances(args.root)
    if args.command == 'instances':
        return [{'instance': info['instance'], 'directory': str(path)} for path, info in found]
    if args.instance:
        found = [entry for entry in found if entry[1]['instance'] == args.instance]
    if len(found) != 1:
        raise RuntimeError('Select exactly one running Standalone with --instance; use instances to list IDs')
    endpoint = found[0]
    if args.command == 'status':
        request = {'operation': 'snapshot'}
    elif args.command == 'parameter':
        request = {'operation': 'setParameter', 'id': args.id, 'value': args.value}
    elif args.command == 'tap':
        # No client timestamp: the native message owner timestamps every tap.
        request = {'operation': 'tapTempo'}
    elif args.command == 'project':
        if args.project_action == 'status':
            request = {'operation': 'project', 'action': 'status'}
        elif args.project_action == 'cancel':
            request = {'operation': 'project', 'action': 'cancel'}
        elif args.project_action == 'forget':
            request = {'operation': 'project', 'action': 'forget'}
        elif args.project_action == 'name':
            request = {'operation': 'project', 'action': 'name', 'projectName': args.name}
        elif args.project_action in ('inspect', 'open'):
            path = Path(args.path).expanduser()
            if not path.is_absolute():
                raise ValueError('project ' + args.project_action + ' --path must be absolute')
            if path.suffix.lower() != '.aionp':
                raise ValueError('project ' + args.project_action + ' --path must end in .aionp')
            if not path.exists():
                return {'ok': False, 'error': 'Project archive does not exist'}
            request = {'operation': 'project', 'action': args.project_action, 'path': str(path)}
            if args.project_action == 'open':
                status = invoke(endpoint, {'operation': 'snapshot'})
                if not status.get('ok'):
                    return status
                request['generation'] = status['generation']
                if args.replace:
                    request['replace'] = True
        elif args.project_action == 'reopen':
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            if not status.get('projectReopenAvailable'):
                return {'ok': False, 'error': 'No recently saved or opened project is available'}
            request = {'operation': 'project', 'action': 'reopen',
                       'generation': status['generation']}
            if args.replace:
                request['replace'] = True
        elif args.project_action == 'recover':
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            if not status.get('projectRecoveryAvailable'):
                return {'ok': False,
                        'error': status.get('projectRecoveryStatus')
                                 or 'No autosave recovery is available'}
            request = {'operation': 'project', 'action': 'recover',
                       'generation': status['generation']}
            if args.replace:
                request['replace'] = True
        else:
            path = Path(args.path).expanduser()
            if not path.is_absolute():
                raise ValueError('project save --path must be absolute')
            if path.suffix.lower() != '.aionp':
                raise ValueError('project save --path must end in .aionp')
            if path.exists() and not args.overwrite:
                return {'ok': False, 'error': 'Project destination exists; pass --overwrite to authorize replacement'}
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            request = {'operation': 'project', 'action': 'save', 'path': str(path),
                       'overwrite': bool(args.overwrite),
                       'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
            if args.name is not None:
                request['projectName'] = args.name
    elif args.command == 'load':
        status = invoke(endpoint, {'operation': 'snapshot'})
        if not status.get('ok'):
            return status
        target = status['tracks'][args.track]
        request = {'operation': 'loadLoop', 'track': args.track,
                   'path': str(Path(args.path).resolve()), 'generation': status['generation'],
                   'clearEpoch': target['clearEpoch'], 'expiresAt': int(time.time() * 1000) + 4000}
    elif args.command in ('loop', 'export'):
        status = invoke(endpoint, {'operation': 'snapshot'})
        if not status.get('ok'):
            return status
        if args.command == 'loop' and args.action in (
                'applyStart', 'quantizeStart', 'nudgeStart', 'speed', 'retrigger', 'normalize',
                'undo', 'redo', 'undoGlobal', 'redoGlobal', 'multiply'):
            # Wait before admission; never blindly replay an admitted command.
            generation = status['generation']
            global_history = args.action in ('undoGlobal', 'redoGlobal')
            clear_epoch = (tuple(t['clearEpoch'] for t in status['tracks']) if global_history
                           else status['tracks'][args.track]['clearEpoch'])
            deadline = time.monotonic() + 3
            while (any(t['state'] == 'finalizing' for t in status['tracks']) if global_history
                   else status['tracks'][args.track]['state'] == 'finalizing'):
                if time.monotonic() >= deadline:
                    return {'ok': False, 'applied': False, 'error': 'Loop is still finalizing; command was not submitted'}
                time.sleep(.01)
                status = invoke(endpoint, {'operation': 'snapshot'})
                if not status.get('ok'):
                    return status
                if status.get('generation') != generation:
                    return {'ok': False, 'applied': False, 'error': 'Audio configuration changed before command admission'}
                if (tuple(t['clearEpoch'] for t in status['tracks']) if global_history
                        else status['tracks'][args.track]['clearEpoch']) != clear_epoch:
                    return {'ok': False, 'applied': False, 'error': 'Loop was cleared before command admission'}
                if time.monotonic() >= deadline:
                    return {'ok': False, 'applied': False, 'error': 'Finalization admission deadline expired; command was not submitted'}
        request = {'operation': 'loop' if args.command == 'loop' else 'exportLoop',
                   'track': args.track, 'generation': status['generation']}
        if args.command == 'loop':
            request.update(action=args.action, value=args.value, expiresAt=int(time.time() * 1000) + 4000)
        else:
            request.update(waveformId=status['tracks'][args.track]['waveformId'], filename=args.filename)
            if args.format == 'float32':
                request['format'] = 'float32'
    elif args.command == 'fullpreset':
        if args.action == 'list':
            request = {'operation': 'fullPreset', 'action': 'list'}
        elif args.action == 'get':
            # Read-only: the native handler returns this target's CURRENT stored
            # FX/chain plus the exact retained pending/terminal evidence. It never
            # admits, renames or advances a request.
            request = {'operation': 'fullPreset', 'action': 'get', 'track': args.track}
        else:
            if args.name is None:
                raise ValueError('fullpreset apply requires --name')
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            request = {'operation': 'fullPreset', 'action': 'apply', 'track': args.track,
                       'name': args.name, 'generation': status['generation']}
    elif args.command in ('eq', 'comp', 'chain', 'arp', 'delay', 'reverb', 'dusk', 'zigz', 'griz', 'distortion', 'overdrive', 'fuzz'):
        status = invoke(endpoint, {'operation': 'snapshot'})
        if not status.get('ok'):
            return status
        effect_key = {'zigz': 'zigZ', 'griz': 'griz'}.get(args.command, args.command)
        if args.command in ('arp', 'delay', 'reverb', 'dusk', 'zigz', 'griz') and args.action != 'get':
            generation, epoch = status['generation'], status['tracks'][args.track]['clearEpoch']
            deadline = time.monotonic() + 3
            while status['tracks'][args.track].get(effect_key + 'Busy'):
                if time.monotonic() >= deadline:
                    return {'ok': False, 'applied': False, 'error': args.command + ' is still busy; command was not submitted'}
                time.sleep(.01)
                status = invoke(endpoint, {'operation': 'snapshot'})
                if not status.get('ok'):
                    return status
                if status.get('generation') != generation or status['tracks'][args.track]['clearEpoch'] != epoch:
                    return {'ok': False, 'applied': False, 'error': args.command + ' ownership changed before command admission'}
        request = {'operation': {'eq': 'equalizer', 'comp': 'compressor', 'chain': 'signalChain', 'arp': 'arp', 'delay': 'delay', 'reverb': 'reverb', 'dusk': 'dusk', 'zigz': 'zigZ', 'griz': 'griz', 'distortion': 'drive', 'overdrive': 'drive', 'fuzz': 'drive'}[args.command], 'track': args.track, 'generation': status['generation'],
                   'action': args.action, 'expiresAt': int(time.time() * 1000) + 4000}
        if args.command in ('distortion', 'overdrive', 'fuzz'):
            request['effect'] = args.command
        if args.command == 'chain' and args.action == 'set':
            if args.order is None:
                raise ValueError('chain set requires an order (use reset for the default)')
            request['order'] = args.order
        elif args.command == 'chain' and args.action == 'preset':
            if args.name is None:
                raise ValueError('chain preset requires --name')
            request['preset'] = args.name
        elif args.action in ('on', 'off'):
            request.update(action='enable', enabled=args.action == 'on')
        elif args.action == 'voice' and args.command == 'arp':
            request.update(voicing=args.voicing)
        elif args.action == 'preset':
            request['preset'] = args.preset
            if args.command == 'reverb' and args.engine:
                request['engine'] = args.engine
        elif args.action == 'engine' and args.command == 'reverb':
            request['engine'] = args.engine
        elif args.action == 'repeats' and args.command == 'delay':
            request.update(repeatMode=args.mode, repeatCount=args.count)
        elif args.action == 'room' and args.command == 'reverb':
            request['room'] = args.room
        elif args.action == 'set':
            if args.command in ('arp', 'delay', 'reverb', 'dusk', 'zigz', 'griz'):
                request.update(parameter=args.parameter, value=args.value)
            else:
                request['values'] = args.values
        elif args.action == 'width':
            request.update(band=args.band, edge=args.edge)
    elif args.command == 'rename':
        request = {'operation': 'renameLoop', 'track': args.track, 'name': args.name}
    elif args.command == 'afx':
        if args.action == 'import':
            if not args.path:
                raise ValueError('afx import requires a .afx path')
            path = Path(args.path).expanduser()
            if not path.is_absolute():
                path = Path.cwd() / path
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            # The native reader enforces the document byte limit, UTF-8 validity
            # and nonempty-file rules. The path is the only payload: the document
            # never has to fit the bounded request envelope.
            request = {'operation': 'afx', 'action': 'importFile', 'path': str(path),
                       'generation': status['generation'], 'enabled': True,
                       'expiresAt': int(time.time() * 1000) + 4000}
        elif args.action == 'status':
            request = {'operation': 'afx', 'action': 'status'}
        elif args.action == 'set':
            if not args.id:
                raise ValueError('afx set requires --id')
            if args.track is None:
                raise ValueError('afx set requires --track')
            if args.gain is None and args.pan is None and args.cutoff is None and \
                    args.resonance is None and args.afx_enabled is None:
                raise ValueError('afx set requires --gain, --pan, --cutoff, --resonance, --on or --off')
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            effect = next((entry for entry in status.get('afx', []) if entry.get('id') == args.id), None)
            if effect is None:
                return {'ok': False, 'error': 'Unknown imported effect identity'}
            values = dict(effect['tracks'][args.track]['values'])
            for name, value in (('gain', args.gain), ('pan', args.pan),
                                ('cutoff', args.cutoff), ('resonance', args.resonance)):
                if value is None:
                    continue
                if name not in values:
                    raise ValueError('afx set: this effect has no %s control' % name)
                values[name] = value
            request = {'operation': 'afx', 'action': 'set', 'id': args.id, 'track': args.track,
                       'values': values, 'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
            if args.afx_enabled is not None:
                request['enabled'] = args.afx_enabled
        else:
            request = {'operation': 'afx', 'action': 'cancel'}
    elif args.command == 'midi':
        if not isinstance(args.data, dict):
            raise ValueError('MIDI --data must be a JSON object')
        request = dict(args.data, operation='midiConfig', action=args.action)
    elif args.command == 'request':
        request = args.json
    else:
        request = {'operation': {'metronome': 'toggleMetronome', 'release-stutter': 'releaseStutter',
                                 'cancel-export': 'cancelExport'}[args.command]}
    if not isinstance(request, dict):
        raise ValueError('Native request must be a JSON object')
    reply = invoke(endpoint, request)
    if args.command == 'project' and args.project_action == 'inspect' and reply.get('ok') and reply.get('queued'):
        wanted = reply.get('requestId')
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if observed.get('projectInspectRequest', 0) > wanted:
                return dict(reply, ok=False, queued=False, error='Project inspect outcome was superseded by another inspect')
            if observed.get('projectInspectRequest') == wanted and not observed.get('projectInspectBusy'):
                state = str(observed.get('projectInspectState', ''))
                if state == 'validated':
                    return dict(reply, queued=False, ok=True, validated=True, state=state,
                                status=observed.get('projectInspectStatus', ''),
                                path=str(Path(request['path'])),
                                project=observed.get('projectInspectSummary'))
                return dict(reply, ok=False, queued=False, validated=False, state=state,
                            error=observed.get('projectInspectStatus')
                            or ('Project inspect ended as ' + (state or 'unknown')))
            time.sleep(.01)
        return dict(reply, ok=False, queued=False,
                    error='Project inspect outcome is unconfirmed; inspect status before retrying')
    if (args.command == 'project' and args.project_action in ('open', 'reopen', 'recover')
            and reply.get('ok') and reply.get('queued')):
        wanted = reply.get('requestId')
        generation = request.get('generation')
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if generation is not None and observed.get('generation') != generation:
                return dict(reply, ok=False, queued=False, applied=False,
                            error='Audio configuration changed before the project open completed')
            if observed.get('projectOpenRequest', 0) > wanted:
                return dict(reply, ok=False, queued=False, applied=False,
                            error='Project open outcome was superseded by another open')
            if observed.get('projectOpenRequest') == wanted and not observed.get('projectOpenBusy'):
                state = str(observed.get('projectOpenState', ''))
                if state == 'opened':
                    opened_path = (str(Path(request['path'])) if 'path' in request
                                   else observed.get('projectRecoveryFilename', '')
                                   if args.project_action == 'recover'
                                   else observed.get('projectReopenFilename', ''))
                    return dict(reply, queued=False, applied=True, state=state,
                                status=observed.get('projectOpenStatus', ''), path=opened_path)
                return dict(reply, ok=False, queued=False, applied=False, state=state,
                            error=observed.get('projectOpenStatus') or ('Project open ended as ' + (state or 'unknown')))
            time.sleep(.01)
        return dict(reply, ok=False, queued=False, applied=False,
                    error='Project open outcome is unconfirmed; inspect status before retrying')
    if args.command == 'project' and args.project_action == 'save' and reply.get('ok') and reply.get('queued'):
        wanted = reply.get('requestId')
        generation = request['generation']
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if observed.get('generation') != generation:
                return dict(reply, ok=False, error='Audio configuration changed before the project save completed')
            if observed.get('projectSaveRequest', 0) > wanted:
                return dict(reply, ok=False, error='Project save outcome was superseded by another save')
            if observed.get('projectSaveRequest') == wanted and not observed.get('projectSaveBusy'):
                state = str(observed.get('projectSaveState', ''))
                if state == 'saved':
                    return dict(reply, queued=False, applied=True, state=state,
                                status=observed.get('projectSaveStatus', ''), path=str(Path(request['path'])))
                return dict(reply, ok=False, queued=False, applied=False, state=state,
                            error=observed.get('projectSaveStatus') or ('Project save ended as ' + (state or 'unknown')))
            time.sleep(.01)
        return dict(reply, ok=False, error='Project save outcome is unconfirmed; inspect status before retrying')
    if args.command == 'afx' and reply.get('ok') and reply.get('afxStatus') == 'no_change':
        # Already the accepted registry: no audio transaction is required and the
        # requested publication is the current state.
        return dict(reply, queued=False, applied=True, status='no_change')
    if args.command == 'afx' and reply.get('ok') and reply.get('afxStatus') == 'queued':
        # Admission is not publication. Report success only for this exact
        # request's own audio acknowledgement; never borrow an older ready
        # record and never treat queued as applied.
        wanted = reply.get('requestId')
        is_value = args.action == 'set'
        generation = request.get('generation')
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if observed.get('generation') != generation:
                return dict(reply, ok=False, queued=False, applied=False, requestId=wanted,
                            error='Audio configuration changed before the AFX transaction completed')
            if is_value:
                if observed.get('afxLastValueRequest') == wanted:
                    status = str(observed.get('afxValueStatus', ''))
                    if status == 'ready':
                        return dict(reply, queued=False, applied=True, status=status, requestId=wanted)
                    return dict(reply, ok=False, queued=False, applied=False, status=status, requestId=wanted,
                                error='AFX value edit ended as ' + (status or 'unknown'))
                if observed.get('afxLastValueRequest', 0) > wanted:
                    return dict(reply, ok=False, queued=False, applied=False, requestId=wanted,
                                error='AFX value outcome was superseded by another request')
            else:
                if observed.get('afxLastRequest') == wanted:
                    status = str(observed.get('afxLastStatus', ''))
                    entry = next((item for item in observed.get('afx', []) if item.get('id') == reply.get('effectId')), None)
                    if status == 'ready':
                        return dict(reply, queued=False, applied=True, status=status, requestId=wanted,
                                    effect=entry)
                    return dict(reply, ok=False, queued=False, applied=False, status=status, requestId=wanted,
                                error='AFX import ended as ' + (status or 'unknown') + '; no publication was reported')
                if observed.get('afxLastRequest', 0) > wanted:
                    return dict(reply, ok=False, queued=False, applied=False, requestId=wanted,
                                error='AFX import outcome was superseded by another request')
            time.sleep(.01)
        return dict(reply, ok=False, queued=False, applied=False, requestId=wanted,
                    error='AFX outcome is unconfirmed; inspect status before retrying')
    if args.command == 'fullpreset' and args.action == 'apply' and reply.get('ok') and reply.get('queued'):
        # Admission is not adoption. Confirm only this request's own retained
        # terminal evidence; never borrow an older ready record or a later
        # request, and never report queued as applied.
        wanted = reply.get('requestId')
        generation = request['generation']
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if observed.get('generation') != generation:
                return dict(reply, ok=False, queued=False, applied=False, requestId=wanted, target=args.track,
                            name=args.name, error='Audio configuration changed before the full preset completed')
            terminal = observed.get('fullPresetTerminal') or {}
            if terminal.get('present') and terminal.get('request') == wanted:
                if terminal.get('target') != args.track or terminal.get('generation') != generation:
                    return dict(reply, ok=False, queued=False, applied=False, requestId=wanted, target=args.track,
                                name=args.name, status=str(terminal.get('status', '')), audioReady=bool(terminal.get('audioReady')),
                                error='Full preset terminal identity does not match this request')
                status = str(terminal.get('status', ''))
                audio_ready = bool(terminal.get('audioReady'))
                accepted = bool(terminal.get('accepted'))
                if status == 'ready' and accepted:
                    return dict(reply, queued=False, applied=True, status='ready', requestId=wanted, target=args.track,
                                name=args.name, audioReady=True, accepted=True)
                if status == 'superseded' and audio_ready:
                    return dict(reply, ok=False, queued=False, applied=False, status='superseded', requestId=wanted,
                                target=args.track, name=args.name, audioReady=True, accepted=False,
                                error='Full preset audio committed but a newer edit superseded presentation adoption')
                return dict(reply, ok=False, queued=False, applied=False, status=status, requestId=wanted,
                            target=args.track, name=args.name, audioReady=audio_ready, accepted=accepted,
                            error='Full preset ended as ' + (status or 'unknown') + '; no adoption was reported')
            if observed.get('fullPresetPending'):
                if observed.get('fullPresetRequest') != wanted or observed.get('fullPresetTarget') != args.track:
                    return dict(reply, ok=False, queued=False, applied=False, requestId=wanted, target=args.track,
                                name=args.name, error='Full preset outcome was superseded by another request')
            time.sleep(.01)
        return dict(reply, ok=False, queued=False, applied=False, requestId=wanted, target=args.track, name=args.name,
                    error='Full preset outcome is unconfirmed; inspect status before retrying')
    if args.command in ('arp', 'delay', 'reverb', 'dusk', 'zigz', 'griz') and reply.get('ok') and reply.get('queued'):
        effect_key = {'zigz': 'zigZ', 'griz': 'griz'}.get(args.command, args.command)
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok') or observed.get('generation') != request['generation']:
                break
            record = observed['tracks'][args.track]
            if record.get(effect_key + 'RequestId') != reply['requestId']:
                break  # Only the exact Arp receipt can confirm this request.
            if not record.get(effect_key + 'Pending'):
                if record.get(effect_key + 'Ready'):
                    return dict(reply, **{'queued': False, 'applied': True, args.command: record[effect_key]})
                return dict(reply, ok=False, applied=False, error=args.command + ' preparation/edit failed or was cancelled')
            time.sleep(.01)
        return dict(reply, ok=False, error=args.command + ' outcome is unconfirmed; inspect status before retrying')
    if args.command in ('loop', 'eq', 'comp', 'chain', 'distortion', 'overdrive', 'fuzz') and reply.get('ok') and reply.get('queued'):
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok') or observed.get('generation') != request['generation']:
                break
            seen = observed.get('lastRequestId', 0)
            if seen == reply['requestId']:
                if observed.get('rejected'):
                    return dict(reply, ok=False, error='Action is unavailable in the current loop state', applied=False)
                return dict(reply, queued=False, applied=True)
            if seen > reply['requestId']:
                break  # Another controller's later outcome cannot prove ours.
            time.sleep(.01)
        return dict(reply, ok=False, error='Command outcome is unconfirmed; inspect status before retrying')
    return reply

if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    sys.stderr.reconfigure(encoding='utf-8')
    try:
        result = main()
        print(json.dumps(result, ensure_ascii=False, allow_nan=False))
        sys.exit(1 if isinstance(result, dict) and not result.get('ok', False) else 0)
    except Exception as error:
        print(json.dumps({'ok': False, 'error': str(error)}, ensure_ascii=False), file=sys.stderr)
        sys.exit(2)
