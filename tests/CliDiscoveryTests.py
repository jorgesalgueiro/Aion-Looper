"""Portable CLI discovery regressions; no running app or audio device needed."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import unittest
from unittest import mock

CLIENT = Path(__file__).resolve().parents[1] / 'tools' / 'aion.py'
SPEC = importlib.util.spec_from_file_location('aion_cli_discovery', CLIENT)
API = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(API)


def retry_transient_io(action, stop, timeout=1.0, delay=.005):
    """Retry short-lived Windows sharing/access errors, bounded by timeout."""
    deadline = time.monotonic() + timeout
    while True:
        try:
            return action()
        except OSError as error:
            if stop.is_set() or time.monotonic() >= deadline:
                raise RuntimeError(
                    f'transient I/O error persisted after {timeout:g}s: {error!r}') from error
            stop.wait(delay)


class CliDiscoveryTests(unittest.TestCase):
    def test_external_status_reaches_healthy_peer_beside_corrupt_endpoint(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bad = root / '000-bad'; bad.mkdir()
            (bad / 'endpoint.json').write_text('{', encoding='utf-8')
            healthy = root / 'healthy'; healthy.mkdir()
            (healthy / 'endpoint.json').write_text(json.dumps(
                {'protocol': 1, 'instance': 'healthy', 'token': 'valid-token'}), encoding='utf-8')
            errors = []
            stop = threading.Event()

            def read_packet():
                def attempt():
                    try:
                        raw = (healthy / 'request.json').read_text(encoding='utf-8')
                    except FileNotFoundError:
                        return None
                    return json.loads(raw)
                return retry_transient_io(attempt, stop)

            def write_response(packet):
                payload = json.dumps({'protocol': 1, 'id': packet['id'],
                    'result': {'ok': True, 'generation': 7}})
                def attempt():
                    temporary = healthy / 'reply.tmp'
                    temporary.write_text(payload, encoding='utf-8')
                    os.replace(temporary, healthy / 'response.json')
                retry_transient_io(attempt, stop)

            def respond():
                try:
                    while not stop.is_set():
                        packet = read_packet()
                        if packet is None:
                            stop.wait(.005)
                            continue
                        self.assertEqual(packet['token'], 'valid-token')
                        self.assertEqual(packet['request'], {'operation': 'snapshot'})
                        self.assertGreater(packet['expiresAt'], int(time.time() * 1000))
                        write_response(packet)
                        return
                except Exception:
                    errors.append(traceback.format_exc())

            server = threading.Thread(target=respond, name='mock-mailbox-responder', daemon=True)
            server.start()
            process = None
            try:
                process = subprocess.Popen(
                    [sys.executable, str(CLIENT), '--root', directory, 'status'],
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                deadline = time.monotonic() + 8
                while process.poll() is None and not errors and time.monotonic() < deadline:
                    time.sleep(.01)
                timed_out = process.poll() is None and not errors
                if process.poll() is None:
                    process.kill()
                stdout, stderr = process.communicate(timeout=2)
                self.assertEqual(errors, [], 'mock mailbox responder failed:\n' + '\n'.join(errors))
                self.assertFalse(timed_out,
                    f'CLI status timed out after 8s: stdout={stdout!r} stderr={stderr!r}')
                self.assertEqual(process.returncode, 0, stderr)
                self.assertEqual(json.loads(stdout), {'ok': True, 'generation': 7})
            finally:
                stop.set()
                if process is not None and process.poll() is None:
                    process.kill()
                    process.communicate()
                server.join(timeout=2)
            self.assertFalse(server.is_alive())
            self.assertEqual(errors, [])

    def test_mock_mailbox_io_retry_is_bounded_and_tolerates_transient_errors(self):
        stop = threading.Event()
        attempts = []
        def flaky():
            attempts.append(len(attempts))
            if len(attempts) < 3:
                raise PermissionError('sharing violation')
            return 'packet'
        self.assertEqual(retry_transient_io(flaky, stop, timeout=1.0), 'packet')
        self.assertEqual(len(attempts), 3)
        with self.assertRaisesRegex(RuntimeError, 'transient I/O error persisted'):
            retry_transient_io(lambda: (_ for _ in ()).throw(OSError('locked')), stop, timeout=0.0)

    def test_bad_endpoint_does_not_hide_a_healthy_instance(self):
        invalid = [b'{', b'\xff', b'[]', b'null',
                   b'{"protocol":true,"instance":"000-bad","token":"x"}',
                   b'{"protocol":1,"instance":"000-bad"}',
                   b'{"protocol":1,"instance":"000-bad","token":null}',
                   b'{"protocol":1,"instance":"000-bad","token":{}}',
                   b'{"protocol":1,"instance":"000-bad","token":""}',
                   b'{"protocol":1,"instance":"000-bad","token":NaN}',
                   b'x' * 2049]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bad = root / '000-bad'; bad.mkdir()
            healthy = root / 'healthy'; healthy.mkdir()
            info = {'protocol': 1, 'instance': 'healthy', 'token': 'valid-token'}
            (healthy / 'endpoint.json').write_text(json.dumps(info), encoding='utf-8')
            for data in invalid:
                with self.subTest(data=data[:100]):
                    (bad / 'endpoint.json').write_bytes(data)
                    self.assertEqual(API.instances(root), [(healthy, info)])

    def test_endpoint_disappearing_during_scan_does_not_hide_healthy_instance(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            bad = root / '000-bad'; bad.mkdir()
            stale = bad / 'endpoint.json'; stale.write_text('{}', encoding='utf-8')
            healthy = root / 'healthy'; healthy.mkdir()
            info = {'protocol': 1, 'instance': 'healthy', 'token': 'valid-token'}
            (healthy / 'endpoint.json').write_text(json.dumps(info), encoding='utf-8')
            original = Path.open
            def open_endpoint(path, *args, **kwargs):
                if path == stale:
                    raise FileNotFoundError('App closed during discovery')
                return original(path, *args, **kwargs)
            with mock.patch.object(Path, 'open', open_endpoint):
                self.assertEqual(API.instances(root), [(healthy, info)])

    def test_explicit_root_works_with_invalid_default_environment(self):
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, AION_CLI_DIR='invalid-relative-default')
            result = subprocess.run([sys.executable, str(CLIENT), '--root', directory,
                                     'instances'], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout), [])

    def test_sampler_transform_commands_share_the_enveloped_request_path(self):
        calls = []
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return {'ok': True, 'generation': 42}
            return {'ok': True, **request, 'requestId': len(calls)}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                for action in ('reverse', 'normalize'):
                    calls.clear()
                    result = API.main(['--root', directory, '--instance', 'healthy',
                                       'sampler', action, '3'])
                    self.assertTrue(result['ok'], result)
                    self.assertEqual(len(calls), 2, calls)
                    self.assertEqual(calls[0], {'operation': 'snapshot'})
                    self.assertEqual(calls[1]['operation'], 'sampler')
                    self.assertEqual(calls[1]['action'], action)
                    self.assertEqual(calls[1]['id'], 3)
                    self.assertEqual(calls[1]['generation'], 42)
                    self.assertIsInstance(calls[1]['expiresAt'], int)
                    self.assertGreater(calls[1]['expiresAt'], int(time.time() * 1000))

    def test_drone_preset_commands_share_snapshot_revision_catalog_and_expiry(self):
        calls = []
        snapshot = {
            'ok': True, 'generation': 42,
            'drones': [{'id': 0, 'synthPreset': 'Cold Bass'}],
            'dronePresets': [{'name': 'Cold Bass', 'group': 'Bass/Lead',
                              'params': {'volume': 0.5, 'osc1Type': 'sawtooth'},
                              'available': True}],
            'droneParamRevisions': [7],
        }
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            return {'ok': True, **request, 'requestId': len(calls)}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                calls.clear()
                listed = API.main(['--root', directory, '--instance', 'healthy',
                                   'drone', 'presets'])
                self.assertTrue(listed['ok'], listed)
                self.assertEqual(listed['presets'], snapshot['dronePresets'])
                calls.clear()
                got = API.main(['--root', directory, '--instance', 'healthy',
                                'drone', 'get', '0'])
                self.assertTrue(got['ok'], got)
                self.assertEqual(got['drone'], snapshot['drones'][0])
                self.assertEqual(got['droneParamRevisions'], [7])
                calls.clear()
                applied = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'preset', '0', 'Cold Bass'])
                self.assertTrue(applied['ok'], applied)
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(calls[0], {'operation': 'snapshot'})
                request = calls[1]
                self.assertEqual(request['operation'], 'drone')
                self.assertEqual(request['action'], 'synthPreset')
                self.assertEqual(request['id'], 0)
                self.assertEqual(request['preset'], 'Cold Bass')
                self.assertEqual(request['expectedRevision'], 7)
                self.assertEqual(request['generation'], 42)
                self.assertIsInstance(request['expiresAt'], int)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'preset', '3', 'Init'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(len(calls), 1, 'unknown drone id sends only the snapshot read')
                calls.clear()
                snapshot_missing = dict(snapshot, droneParamRevisions=[])
                with mock.patch.object(API, 'invoke',
                        side_effect=lambda endpoint, request: snapshot_missing
                        if request == {'operation': 'snapshot'} else {'ok': True}):
                    refused = API.main(['--root', directory, '--instance', 'healthy',
                                        'drone', 'preset', '0', 'Init'])
                self.assertFalse(refused['ok'], refused)
                self.assertIn('revision unavailable', refused['error'])

    def test_drone_user_preset_commands_expose_list_save_apply_delete(self):
        calls = []
        snapshot = {
            'ok': True, 'generation': 55,
            'drones': [{'id': 0, 'synthPreset': 'My Lead'}],
            'droneParamRevisions': [12],
            'droneUserPresetRevision': 8,
            'droneUserPresets': [{'id': 1, 'name': 'My Lead'}],
        }
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            return {'ok': True, **request, 'libraryRevision': 9, 'paramRevision': 13}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                calls.clear()
                listed = API.main(['--root', directory, '--instance', 'healthy',
                                   'drone', 'user-presets'])
                self.assertTrue(listed['ok'], listed)
                self.assertEqual(calls, [{'operation': 'drone', 'action': 'userPresetList'}])
                calls.clear()
                got = API.main(['--root', directory, '--instance', 'healthy',
                                'drone', 'get', '0'])
                self.assertTrue(got['ok'], got)
                self.assertEqual(got['droneUserPresets'], snapshot['droneUserPresets'])
                self.assertEqual(got['droneUserPresetRevision'], 8)
                calls.clear()
                saved = API.main(['--root', directory, '--instance', 'healthy',
                                  'drone', 'user-preset-save', '0', 'My Lead'])
                self.assertTrue(saved['ok'], saved)
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(calls[0], {'operation': 'snapshot'})
                request = calls[1]
                self.assertEqual(request['operation'], 'drone')
                self.assertEqual(request['action'], 'userPresetSave')
                self.assertEqual(request['id'], 0)
                self.assertEqual(request['name'], 'My Lead')
                self.assertEqual(request['expectedRevision'], 12)
                self.assertEqual(request['expectedLibraryRevision'], 8)
                self.assertEqual(request['generation'], 55)
                self.assertIsInstance(request['expiresAt'], int)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                applied = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'user-preset-apply', '0', '1'])
                self.assertTrue(applied['ok'], applied)
                self.assertEqual(len(calls), 2, calls)
                request = calls[1]
                self.assertEqual((request['operation'], request['action']), ('drone', 'userPresetApply'))
                self.assertEqual((request['id'], request['presetId']), (0, 1))
                self.assertEqual((request['expectedRevision'], request['expectedLibraryRevision']), (12, 8))
                self.assertEqual(request['generation'], 55)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                deleted = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'user-preset-delete', '1'])
                self.assertTrue(deleted['ok'], deleted)
                self.assertEqual(len(calls), 2, calls)
                request = calls[1]
                self.assertEqual((request['operation'], request['action']), ('drone', 'userPresetDelete'))
                self.assertEqual(request['presetId'], 1)
                self.assertEqual(request['expectedLibraryRevision'], 8)
                self.assertEqual(request['generation'], 55)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                renamed = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'user-preset-rename', '1', 'My Lead Renamed'])
                self.assertTrue(renamed['ok'], renamed)
                self.assertEqual(len(calls), 2, calls)
                request = calls[1]
                self.assertEqual((request['operation'], request['action']), ('drone', 'userPresetRename'))
                self.assertEqual((request['presetId'], request['name']), (1, 'My Lead Renamed'))
                self.assertEqual(request['expectedLibraryRevision'], 8)
                self.assertEqual(request['generation'], 55)
                self.assertIsInstance(request['expiresAt'], int)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'user-preset-rename', '0', 'Bad'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(len(calls), 1, 'invalid rename preset id sends only the snapshot read')
                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'user-preset-save', '4', 'Outside'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(len(calls), 1, 'unknown drone id sends only the snapshot read')
                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'user-preset-delete', '0'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(len(calls), 1, 'invalid preset id sends only the snapshot read')
                missing = dict(snapshot)
                missing.pop('droneUserPresetRevision')
                calls.clear()
                with mock.patch.object(API, 'invoke',
                        side_effect=lambda endpoint, request: missing
                        if request == {'operation': 'snapshot'} else {'ok': True}):
                    refused = API.main(['--root', directory, '--instance', 'healthy',
                                        'drone', 'user-preset-save', '0', 'No Revision'])
                self.assertFalse(refused['ok'], refused)
                self.assertIn('User preset revision unavailable', refused['error'])

    def test_drone_export_command_uses_validated_shared_request(self):
        calls = []
        snapshot = {'ok': True, 'generation': 77,
                    'drones': [{'id': 0, 'name': 'Night'}], 'audioReady': True}
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            if request.get('filename') == 'Bad Name.wav':
                return {'ok': False, 'error': 'Invalid WAV filename'}
            return {'ok': True, **request}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                calls.clear()
                exported = API.main(['--root', directory, '--instance', 'healthy',
                                     'drone', 'export', '0', 'Night_Drone_1.wav'])
                self.assertTrue(exported['ok'], exported)
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(calls[0], {'operation': 'snapshot'})
                request = calls[1]
                self.assertEqual(request['operation'], 'drone')
                self.assertEqual(request['action'], 'export')
                self.assertEqual(request['id'], 0)
                self.assertEqual(request['filename'], 'Night_Drone_1.wav')
                self.assertEqual(request['generation'], 77)
                self.assertIsInstance(request['expiresAt'], int)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'export', '3', 'Night_Drone_1.wav'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(len(calls), 1, 'unknown drone id sends only the snapshot read')
                calls.clear()
                rejected = API.main(['--root', directory, '--instance', 'healthy',
                                     'drone', 'export', '0', 'Bad Name.wav'])
                self.assertFalse(rejected['ok'], rejected)
                self.assertEqual(rejected['error'], 'Invalid WAV filename')
                self.assertEqual(len(calls), 2)

    def test_drone_param_command_uses_shared_request_for_percussion_controls(self):
        calls = []
        snapshot = {'ok': True, 'generation': 31, 'drones': [{'id': 0}]}
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            return {'ok': True, **request}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                for raw, expected in (('0.75', 0.75), ('kick', 'kick'), ('"snare"', 'snare'), ('2', 2)):
                    calls.clear()
                    receipt = API.main(['--root', directory, '--instance', 'healthy',
                                        'drone', 'param', '0', 'model' if raw in ('kick', '"snare"', '2') else 'strike', raw])
                    self.assertTrue(receipt['ok'], receipt)
                    self.assertEqual(len(calls), 2, calls)
                    self.assertEqual(calls[0], {'operation': 'snapshot'})
                    request = calls[1]
                    self.assertEqual(request['operation'], 'drone')
                    self.assertEqual(request['action'], 'param')
                    self.assertEqual(request['id'], 0)
                    self.assertEqual(request['key'], 'model' if raw in ('kick', '"snare"', '2') else 'strike')
                    self.assertEqual(request['value'], expected)
                    self.assertEqual(request['generation'], 31)
                    self.assertIsInstance(request['expiresAt'], int)
                    self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'drone', 'param', '3', 'model', 'kick'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(len(calls), 1, 'unknown drone id sends only the snapshot read')

    def test_drone_param_command_forwards_texture_model_and_parameters(self):
        calls = []
        snapshot = {'ok': True, 'generation': 41, 'drones': [{'id': 0}]}
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            return {'ok': True, **request}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                for key, raw, expected in (('model', 'texture', 'texture'),
                                           ('textureMorph', '0.35', 0.35),
                                           ('textureMotion', '0.6', 0.6),
                                           ('textureGrain', '0.45', 0.45)):
                    calls.clear()
                    receipt = API.main(['--root', directory, '--instance', 'healthy',
                                        'drone', 'param', '0', key, raw])
                    self.assertTrue(receipt['ok'], receipt)
                    self.assertEqual(len(calls), 2, calls)
                    request = calls[1]
                    self.assertEqual(request['operation'], 'drone')
                    self.assertEqual(request['action'], 'param')
                    self.assertEqual(request['id'], 0)
                    self.assertEqual(request['key'], key)
                    self.assertEqual(request['value'], expected)
                    self.assertEqual(request['generation'], 41)

    def test_drone_param_command_forwards_natural_model_and_controls(self):
        calls = []
        snapshot = {'ok': True, 'generation': 49, 'drones': [{'id': 0}]}
        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            return {'ok': True, **request}
        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                for key, raw, expected in (('model', 'natural', 'natural'),
                                           ('model', 'skin', 'skin'),
                                           ('model', 'wood', 'wood'),
                                           ('strike', '0.65', 0.65),
                                           ('modal', '0.55', 0.55)):
                    calls.clear()
                    receipt = API.main(['--root', directory, '--instance', 'healthy',
                                        'drone', 'param', '0', key, raw])
                    self.assertTrue(receipt['ok'], receipt)
                    self.assertEqual(len(calls), 2, calls)
                    request = calls[1]
                    self.assertEqual(request['operation'], 'drone')
                    self.assertEqual(request['action'], 'param')
                    self.assertEqual(request['id'], 0)
                    self.assertEqual(request['key'], key)
                    self.assertEqual(request['value'], expected)
                    self.assertEqual(request['generation'], 49)

    def test_hosted_instrument_commands_use_shared_generation_and_expiry_fence(self):
        calls = []
        base_snapshot = {'ok': True, 'generation': 61, 'hostedInstrument': {
            'selected': False, 'format': '', 'identifier': '', 'uniqueId': 0,
            'stateBytes': 0, 'status': 'empty'}}

        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return base_snapshot
            if request.get('action') == 'discover' and request.get('paths') == ['C:/bad']:
                return {'ok': False, 'error': 'Hosted plugin discovery failed'}
            if request.get('action') == 'load' and request.get('identifier') == 'missing.vst3':
                return {'ok': False, 'error': 'Hosted instrument unavailable'}
            return {'ok': True, **request, 'hostedInstrument': base_snapshot['hostedInstrument']}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                calls.clear()
                formats = API.main(['--root', directory, '--instance', 'healthy', 'hosted', 'formats'])
                self.assertTrue(formats['ok'], formats)
                self.assertEqual(calls, [{'operation': 'hostedInstrument', 'action': 'formats'}])

                calls.clear()
                discovered = API.main(['--root', directory, '--instance', 'healthy',
                                       'hosted', 'discover', '--path', 'C:/plugins'])
                self.assertTrue(discovered['ok'], discovered)
                self.assertEqual(calls, [{'operation': 'hostedInstrument', 'action': 'discover',
                                          'paths': ['C:/plugins']}])

                calls.clear()
                got = API.main(['--root', directory, '--instance', 'healthy', 'hosted', 'get'])
                self.assertTrue(got['ok'], got)
                self.assertEqual(calls, [{'operation': 'hostedInstrument', 'action': 'get'}])

                for command, expected in (
                        (['hosted', 'load', '--format', 'VST3', '--identifier', 'tone.vst3',
                          '--unique-id', '1095327566', '--state', 'AQID'],
                         {'action': 'load', 'format': 'VST3', 'identifier': 'tone.vst3',
                          'uniqueId': 1095327566, 'state': 'AQID'}),
                        (['hosted', 'set-state', '--state', 'BAUG'],
                         {'action': 'setState', 'state': 'BAUG'}),
                        (['hosted', 'unload'], {'action': 'unload'})):
                    calls.clear()
                    result = API.main(['--root', directory, '--instance', 'healthy', *command])
                    self.assertTrue(result['ok'], result)
                    self.assertEqual(len(calls), 2, calls)
                    self.assertEqual(calls[0], {'operation': 'snapshot'})
                    request = calls[1]
                    self.assertEqual(request['operation'], 'hostedInstrument')
                    self.assertEqual(request['generation'], 61)
                    self.assertIsInstance(request['expiresAt'], int)
                    self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                    for key, value in expected.items():
                        self.assertEqual(request[key], value)

                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'hosted', 'load', '--format', 'LV2',
                                    '--identifier', 'missing.vst3', '--unique-id', '7'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(refused['error'], 'Hosted instrument unavailable')
                self.assertEqual(len(calls), 2)

                calls.clear()
                input_set = API.main(['--root', directory, '--instance', 'healthy',
                                      'input', 'set', '--source', 'hosted-instrument'])
                self.assertTrue(input_set['ok'], input_set)
                self.assertEqual(calls[1]['operation'], 'mixer')
                self.assertEqual(calls[1]['action'], 'set')
                self.assertEqual(calls[1]['sourceMode'], 'hosted-instrument')

    def test_hosted_effect_commands_use_shared_generation_and_expiry_fence(self):
        calls = []
        base_snapshot = {'ok': True, 'generation': 62, 'hostedEffect': {
            'selected': False, 'format': '', 'identifier': '', 'uniqueId': 0,
            'stateBytes': 0, 'bypass': False, 'latencySamples': 0, 'status': 'empty'}}

        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return base_snapshot
            if request.get('action') == 'bypass' and request.get('bypass') is True:
                return {'ok': True, **request, 'hostedEffect': {**base_snapshot['hostedEffect'], 'selected': True, 'bypass': True}}
            if request.get('action') == 'setState' and request.get('state') == 'bad!':
                return {'ok': False, 'error': 'Hosted effect state is invalid'}
            return {'ok': True, **request, 'hostedEffect': base_snapshot['hostedEffect']}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                calls.clear()
                got = API.main(['--root', directory, '--instance', 'healthy', 'hosted-effect', 'get'])
                self.assertTrue(got['ok'], got)
                self.assertEqual(calls, [{'operation': 'hostedEffect', 'action': 'get'}])

                calls.clear()
                got_placement = API.main(['--root', directory, '--instance', 'healthy',
                                          'hosted-effect', 'get', '--placement-id', '7'])
                self.assertTrue(got_placement['ok'], got_placement)
                self.assertEqual(calls, [{'operation': 'hostedEffect', 'action': 'get',
                                          'placementId': 7}])

                for command, expected in (
                        (['hosted-effect', 'bypass'],
                         {'action': 'bypass', 'bypass': True}),
                        (['hosted-effect', 'bypass', '--off'],
                         {'action': 'bypass', 'bypass': False}),
                        (['hosted-effect', 'bypass', '--placement-id', '7'],
                         {'action': 'bypass', 'bypass': True, 'placementId': 7}),
                        (['hosted-effect', 'unload'], {'action': 'unload'}),
                        (['hosted-effect', 'unload', '--placement-id', '7'],
                         {'action': 'unload', 'placementId': 7}),
                        (['hosted-effect', 'set-state', '--state', 'BAUG'],
                         {'action': 'setState', 'state': 'BAUG'}),
                        (['hosted-effect', 'set-state', '--state', 'BAUG', '--placement-id', '7'],
                         {'action': 'setState', 'state': 'BAUG', 'placementId': 7})):
                    calls.clear()
                    result = API.main(['--root', directory, '--instance', 'healthy', *command])
                    self.assertTrue(result['ok'], result)
                    self.assertEqual(len(calls), 2, calls)
                    self.assertEqual(calls[0], {'operation': 'snapshot'})
                    request = calls[1]
                    self.assertEqual(request['operation'], 'hostedEffect')
                    self.assertEqual(request['generation'], 62)
                    self.assertIsInstance(request['expiresAt'], int)
                    self.assertGreater(request['expiresAt'], int(time.time() * 1000))
                    for key, value in expected.items():
                        self.assertEqual(request[key], value)

                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'hosted-effect', 'set-state', '--state', 'bad!'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(refused['error'], 'Hosted effect state is invalid')
                self.assertEqual(len(calls), 2)

    def test_input_chain_bracket_reference_uses_generation_and_expiry_fence(self):
        calls = []
        snapshot = {'ok': True, 'generation': 81,
                    'mixer': {'inputs': [{'hostedEffects': []}]}}

        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            return {'ok': True, **request, 'mixer': {'inputs': [{'hostedEffects': []}]}}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                calls.clear()
                native = API.main(['--root', directory, '--instance', 'healthy',
                                   'input', 'chain', 'QCD'])
                self.assertTrue(native['ok'], native)
                self.assertEqual(calls[1], {'operation': 'mixer', 'action': 'chain',
                                            'generation': 81, 'inputId': 0, 'order': 'QCD'})

                calls.clear()
                hosted = API.main(['--root', directory, '--instance', 'healthy',
                                   'input', 'chain', 'Q[C1]T[C1]'])
                self.assertTrue(hosted['ok'], hosted)
                self.assertEqual(calls[0], {'operation': 'snapshot'})
                request = calls[1]
                self.assertEqual(request['operation'], 'mixer')
                self.assertEqual(request['action'], 'chain')
                self.assertEqual(request['inputId'], 0)
                self.assertEqual(request['order'], 'Q[C1]T[C1]')
                self.assertEqual(request['generation'], 81)
                self.assertIsInstance(request['expiresAt'], int)
                self.assertGreater(request['expiresAt'], int(time.time() * 1000))

    def test_plugin_library_commands_use_shared_generation_and_expiry_fence(self):
        calls = []
        snapshot = {'ok': True, 'generation': 73,
                    'pluginLibrary': {'entries': [{'key': 1, 'reference': 'C1'}]}}

        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot
            if request.get('action') == 'open' and request.get('key') == 99:
                return {'ok': False, 'error': 'Unknown plugin key'}
            return {'ok': True, **request,
                    'pluginLibrary': {'entries': []}}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                listed = API.main(['--root', directory, '--instance', 'healthy', 'plugins', 'list'])
                self.assertTrue(listed['ok'], listed)
                self.assertEqual(calls, [{'operation': 'pluginLibrary', 'action': 'list'}])

                calls.clear()
                scanned = API.main(['--root', directory, '--instance', 'healthy',
                                    'plugins', 'scan', '--path', 'C:/plugins'])
                self.assertTrue(scanned['ok'], scanned)
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(calls[0], {'operation': 'snapshot'})
                self.assertEqual(calls[1]['operation'], 'pluginLibrary')
                self.assertEqual(calls[1]['action'], 'scan')
                self.assertEqual(calls[1]['paths'], ['C:/plugins'])
                self.assertEqual(calls[1]['generation'], 73)
                self.assertIsInstance(calls[1]['expiresAt'], int)
                self.assertGreater(calls[1]['expiresAt'], int(time.time() * 1000))

                commands = (
                    (['plugins', 'add', '--reference', 'C1', '--format', 'VST3',
                      '--identifier', 'tone.vst3', '--unique-id', '1234'],
                     {'action': 'add', 'reference': 'C1', 'format': 'VST3',
                      'identifier': 'tone.vst3', 'uniqueId': 1234}),
                    (['plugins', 'rename', '--key', '4', '--reference', 'EQ1'],
                     {'action': 'rename', 'key': 4, 'reference': 'EQ1'}),
                    (['plugins', 'remove', '--key', '5'], {'action': 'remove', 'key': 5}),
                    (['plugins', 'open', '--key', '6'], {'action': 'open', 'key': 6}),
                    (['plugins', 'bypass', '--key', '7'],
                     {'action': 'bypass', 'key': 7, 'bypass': True}),
                    (['plugins', 'bypass', '--key', '7', '--off'],
                     {'action': 'bypass', 'key': 7, 'bypass': False}),
                    (['plugins', 'unload', '--key', '8'], {'action': 'unload', 'key': 8}),
                )
                for command, expected in commands:
                    calls.clear()
                    result = API.main(['--root', directory, '--instance', 'healthy', *command])
                    self.assertTrue(result['ok'], result)
                    self.assertEqual(len(calls), 2, calls)
                    self.assertEqual(calls[0], {'operation': 'snapshot'})
                    self.assertEqual(calls[1]['generation'], 73)
                    for key, value in expected.items():
                        self.assertEqual(calls[1][key], value)

                calls.clear()
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'plugins', 'open', '--key', '99'])
                self.assertFalse(refused['ok'], refused)
                self.assertEqual(refused['error'], 'Unknown plugin key')
                self.assertEqual(len(calls), 2, calls)

    def test_plugin_folder_commands_use_shared_requests_and_report_scan_state(self):
        def scan_state(active=False, serial=0, completed=0, status='Idle', error=''):
            return {'active': active, 'status': status, 'serial': serial,
                    'completedSerial': completed, 'truncated': False, 'error': error,
                    'chooserOpen': False, 'chooserStatus': ''}
        native = {
            'folders': [],
            'scan': scan_state(),
            'plugins': [],
        }
        calls = []

        def snapshot():
            return {'ok': True, 'generation': 73,
                    'pluginScanFolders': list(native['folders']),
                    'pluginScan': dict(native['scan'])}

        def invoke(endpoint, request):
            calls.append(request)
            if request == {'operation': 'snapshot'}:
                return snapshot()
            self.assertEqual(request.get('operation'), 'pluginLibrary', request)
            action = request.get('action')
            if action == 'getPaths':
                return {'ok': True, 'folders': list(native['folders']),
                        'scanState': dict(native['scan'])}
            if action == 'addPath':
                path = request.get('path')
                if path == 'missing':
                    return {'ok': False, 'error': 'Plugin scan folder does not exist: missing'}
                if path in native['folders']:
                    return {'ok': False, 'error': 'Plugin scan folder already exists: ' + path}
                native['folders'].append(path)
                reply = {'ok': True, 'folders': list(native['folders']),
                         'scanState': dict(native['scan'])}
                if path == 'warning-folder':
                    reply['warning'] = 'backup cleanup recovery required'
                return reply
            if action == 'removePath':
                path = request.get('path')
                if path not in native['folders']:
                    return {'ok': False, 'error': 'Unknown plugin scan folder: ' + str(path)}
                native['folders'].remove(path)
                return {'ok': True, 'folders': list(native['folders']),
                        'scanState': dict(native['scan'])}
            if action == 'cancelScan':
                if native['scan']['active']:
                    native['scan']['status'] = 'Cancelling plugin scan...'
                return {'ok': True, 'scanState': dict(native['scan'])}
            if action == 'scanState':
                return {'ok': True, 'folders': list(native['folders']),
                        'scanState': dict(native['scan'])}
            if action == 'scanResult':
                return {'ok': True, 'folders': list(native['folders']),
                        'scanState': dict(native['scan']),
                        'plugins': list(native['plugins']),
                        'truncated': False, 'error': native['scan']['error'],
                        'status': native['scan']['status'],
                        'completedSerial': native['scan']['completedSerial']}
            raise AssertionError('unexpected pluginLibrary action ' + str(action))

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=invoke):
                listed = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'get-paths'])
                self.assertTrue(listed['ok'], listed)
                self.assertEqual(calls, [{'operation': 'pluginLibrary', 'action': 'getPaths'}])
                self.assertEqual(listed['state'], 'idle')
                self.assertEqual(listed['folders'], [])

                calls.clear()
                added = API.main(['--root', directory, '--instance', 'healthy',
                                  'plugins', 'add-path', 'folder-a'])
                self.assertTrue(added['ok'], added)
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(calls[0], {'operation': 'snapshot'})
                self.assertEqual(calls[1]['operation'], 'pluginLibrary')
                self.assertEqual(calls[1]['action'], 'addPath')
                self.assertEqual(calls[1]['path'], 'folder-a')
                self.assertEqual(calls[1]['generation'], 73)
                self.assertIsInstance(calls[1]['expiresAt'], int)
                self.assertGreater(calls[1]['expiresAt'], int(time.time() * 1000))
                self.assertEqual(added['folders'], ['folder-a'])
                self.assertEqual(added['state'], 'idle')

                calls.clear()
                warned = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'add-folder', 'warning-folder'])
                self.assertTrue(warned['ok'], warned)
                self.assertEqual(warned['warning'], 'backup cleanup recovery required')
                self.assertEqual(warned['folders'], ['folder-a', 'warning-folder'])
                self.assertEqual(calls[1]['action'], 'addPath')
                self.assertEqual(calls[1]['path'], 'warning-folder')

                calls.clear()
                reloaded = API.main(['--root', directory, '--instance', 'healthy',
                                     'plugins', 'folders'])
                self.assertTrue(reloaded['ok'], reloaded)
                self.assertEqual(calls, [{'operation': 'pluginLibrary', 'action': 'getPaths'}])
                self.assertEqual(reloaded['folders'], ['folder-a', 'warning-folder'])

                calls.clear()
                duplicate = API.main(['--root', directory, '--instance', 'healthy',
                                      'plugins', 'add-path', 'folder-a'])
                self.assertFalse(duplicate['ok'], duplicate)
                self.assertIn('already exists', duplicate['error'])
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(native['folders'], ['folder-a', 'warning-folder'])

                calls.clear()
                removed = API.main(['--root', directory, '--instance', 'healthy',
                                    'plugins', 'remove-path', 'folder-a'])
                self.assertTrue(removed['ok'], removed)
                self.assertEqual(len(calls), 2, calls)
                self.assertEqual(calls[1]['action'], 'removePath')
                self.assertEqual(calls[1]['path'], 'folder-a')
                self.assertEqual(removed['folders'], ['warning-folder'])
                self.assertEqual(removed['state'], 'idle')

                calls.clear()
                missing = API.main(['--root', directory, '--instance', 'healthy',
                                    'plugins', 'remove-path', 'missing'])
                self.assertFalse(missing['ok'], missing)
                self.assertIn('Unknown plugin scan folder', missing['error'])
                self.assertEqual(native['folders'], ['warning-folder'])

                native['scan'] = scan_state(True, 4, 3, 'Scanning 2 plugin folders...')
                calls.clear()
                active = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'scan-state'])
                self.assertTrue(active['ok'], active)
                self.assertEqual(calls, [{'operation': 'pluginLibrary', 'action': 'scanState'}])
                self.assertEqual(active['state'], 'active')

                calls.clear()
                cancelling = API.main(['--root', directory, '--instance', 'healthy',
                                       'plugins', 'cancel-scan'])
                self.assertTrue(cancelling['ok'], cancelling)
                self.assertEqual(calls, [{'operation': 'pluginLibrary', 'action': 'cancelScan'}])
                self.assertEqual(cancelling['state'], 'active')
                self.assertEqual(cancelling['scanState']['status'], 'Cancelling plugin scan...')

                native['plugins'] = [{'name': 'Scan', 'format': 'LV2'}]
                native['scan'] = scan_state(False, 4, 4, 'Scan complete: 1 plugins discovered')
                calls.clear()
                result = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'scan-result'])
                self.assertTrue(result['ok'], result)
                self.assertEqual(calls, [{'operation': 'pluginLibrary', 'action': 'scanResult'}])
                self.assertEqual(result['state'], 'completed')
                self.assertEqual(result['plugins'], native['plugins'])

                for state_value, expected in (
                        (scan_state(False, 5, 5, 'Scan cancelled', 'Plugin scan cancelled'), 'cancelled'),
                        (scan_state(False, 6, 6, 'Scan failed: Hosted plugin discovery failed',
                                    'Hosted plugin discovery failed'), 'failed'),
                        (scan_state(False, 7, 6, 'Scanning 2 plugin folders...'), 'failed-start')):
                    native['scan'] = state_value
                    observed = API.main(['--root', directory, '--instance', 'healthy',
                                         'plugins', 'scan-state'])
                    self.assertTrue(observed['ok'], observed)
                    self.assertEqual(observed['state'], expected)

    def test_plugin_scan_terminal_prefixes_outrank_cancel_warning_in_status(self):
        def state(active=False, serial=0, completed=0, status='Idle', error=''):
            return {'active': active, 'status': status, 'serial': serial,
                    'completedSerial': completed, 'truncated': False, 'error': error,
                    'chooserOpen': False, 'chooserStatus': ''}

        warning = 'Inaccessible folder: C:/Users/jorge/Documents/Cancelled set/Plugins'
        completed_status = 'Scan complete: 0 plugins discovered (' + warning + ')'
        failed_status = 'Scan failed: ' + warning
        completed_state = state(False, 3, 3, completed_status, warning)
        failed_state = state(False, 4, 4, failed_status, warning)

        # Native terminal prefixes stay authoritative even when warning detail
        # embeds a path containing "cancel".
        for status_value, error_value, expected_state, expected_ok in (
                (completed_status, warning, 'completed', True),
                (failed_status, warning, 'failed', False),
                ('Scan failed: Plugin scan cancelled', 'Plugin scan cancelled', 'failed', False),
                ('Scan cancelled', 'Plugin scan cancelled', 'cancelled', False)):
            scan = state(False, 3, 3, status_value, error_value)
            self.assertEqual(API.classify_plugin_scan(scan), expected_state, status_value)
            reply = API.plugin_scan_result_reply({
                'ok': True, 'folders': [], 'scanState': scan, 'plugins': [],
                'truncated': False, 'error': error_value, 'status': status_value,
                'completedSerial': 3})
            self.assertEqual(reply['state'], expected_state, status_value)
            self.assertEqual(reply['ok'], expected_ok, status_value)

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})

            # Direct scan-result CLI path preserves the native read ok status and
            # reports the truthful derived state for completed and failed scans.
            for scan, expected_state in (
                    (completed_state, 'completed'),
                    (failed_state, 'failed')):
                def scan_result_invoke(endpoint_arg, request, scan=scan):
                    self.assertEqual(request, {'operation': 'pluginLibrary', 'action': 'scanResult'})
                    return {'ok': True, 'folders': [], 'scanState': scan,
                            'plugins': [], 'truncated': False,
                            'error': scan['error'], 'status': scan['status'],
                            'completedSerial': scan['completedSerial']}
                with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                        mock.patch.object(API, 'invoke', side_effect=scan_result_invoke):
                    result = API.main(['--root', directory, '--instance', 'healthy',
                                       'plugins', 'scan-result'])
                self.assertEqual(result['state'], expected_state, result)
                self.assertTrue(result['ok'], result)

            # scan-folders waiting path classifies the same terminal prefix.
            def run_wait(result_state, generation):
                started_serial = result_state['serial']
                calls = []

                def wait_invoke(endpoint_arg, request):
                    calls.append(request)
                    if request == {'operation': 'snapshot'}:
                        if len(calls) == 1:
                            return {'ok': True, 'generation': generation,
                                    'pluginScanFolders': [],
                                    'pluginScan': state(False, started_serial - 1,
                                                        started_serial - 1)}
                        if len(calls) == 2:
                            return {'ok': True, 'generation': generation,
                                    'pluginScanFolders': [],
                                    'pluginScan': state(True, started_serial,
                                                        started_serial - 1,
                                                        'Scanning 1 plugin folder...')}
                        return {'ok': True, 'generation': generation,
                                'pluginScanFolders': [], 'pluginScan': result_state}
                    if request.get('action') == 'scanFolders':
                        return {'ok': True, 'scanning': True,
                                'scanState': state(True, started_serial, started_serial - 1,
                                                   'Scanning 1 plugin folder...')}
                    if request.get('action') == 'scanResult':
                        return {'ok': True, 'folders': [], 'scanState': result_state,
                                'plugins': [], 'truncated': False,
                                'error': result_state['error'],
                                'status': result_state['status'],
                                'completedSerial': started_serial}
                    raise AssertionError(request)

                with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                        mock.patch.object(API, 'invoke', side_effect=wait_invoke), \
                        mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                    return API.main(['--root', directory, '--instance', 'healthy',
                                     'plugins', 'scan-folders', '--timeout', '5']), calls

            waited_completed, completed_calls = run_wait(completed_state, 61)
            self.assertTrue(waited_completed['ok'], waited_completed)
            self.assertEqual(waited_completed['state'], 'completed')
            self.assertEqual(waited_completed['status'], completed_status)
            self.assertEqual(waited_completed['error'], warning)
            self.assertEqual(sum(1 for c in completed_calls
                                 if c.get('action') == 'scanResult'), 1)

            waited_failed, failed_calls = run_wait(failed_state, 62)
            self.assertFalse(waited_failed['ok'], waited_failed)
            self.assertEqual(waited_failed['state'], 'failed')
            self.assertEqual(waited_failed['status'], failed_status)
            self.assertIn(warning, waited_failed['error'])
            self.assertEqual(sum(1 for c in failed_calls
                                 if c.get('action') == 'scanResult'), 1)

    def test_plugin_folder_scan_waits_and_reports_terminal_states_once(self):
        def state(active=False, serial=0, completed=0, status='Idle', error=''):
            return {'active': active, 'status': status, 'serial': serial,
                    'completedSerial': completed, 'truncated': False, 'error': error,
                    'chooserOpen': False, 'chooserStatus': ''}

        def run(folder, script):
            calls = []
            endpoint = (Path(folder), {'instance': 'healthy', 'token': 'valid-token'})
            script.calls = calls
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=script), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                result = API.main(['--root', folder, '--instance', 'healthy',
                                   'plugins', 'scan-folders', '--timeout', '5'])
            return result, calls

        with tempfile.TemporaryDirectory() as directory:
            completed = state(False, 3, 3, 'Scan complete: 2 plugins discovered')
            active = state(True, 3, 2, 'Scanning 1 plugin folder...')
            snapshots = iter([
                {'ok': True, 'generation': 10, 'pluginScanFolders': ['folder-a'],
                 'pluginScan': state(False, 2, 2, 'Scan complete: 1 plugins discovered')},
                {'ok': True, 'generation': 10, 'pluginScanFolders': ['folder-a'],
                 'pluginScan': active},
                {'ok': True, 'generation': 10, 'pluginScanFolders': ['folder-a'],
                 'pluginScan': completed},
            ])
            plugins = [{'name': 'A', 'format': 'LV2'}, {'name': 'B', 'format': 'VST3'}]

            def completed_invoke(endpoint, request):
                calls = completed_invoke.calls
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return next(snapshots)
                if request.get('action') == 'scanFolders':
                    self.assertEqual(request['generation'], 10)
                    self.assertIsInstance(request['expiresAt'], int)
                    return {'ok': True, 'scanning': True, 'scanState': active}
                if request.get('action') == 'scanResult':
                    return {'ok': True, 'folders': ['folder-a'], 'scanState': completed,
                            'plugins': plugins, 'truncated': False, 'error': '',
                            'status': completed['status'], 'completedSerial': 3}
                raise AssertionError(request)

            completed_invoke.calls = []
            result, calls = run(directory, completed_invoke)
            self.assertTrue(result['ok'], result)
            self.assertEqual(result['state'], 'completed')
            self.assertEqual(result['plugins'], plugins)
            self.assertEqual(result['scanState'], completed)
            self.assertEqual([c.get('action', c.get('operation')) for c in calls],
                             ['snapshot', 'scanFolders', 'snapshot', 'snapshot', 'scanResult'])

            # --no-wait reports only the accepted active scan and never polls.
            active_snapshot = {'ok': True, 'generation': 11, 'pluginScanFolders': ['folder-a'],
                               'pluginScan': state(False, 2, 2)}
            nowait_active = state(True, 4, 2, 'Scanning 1 plugin folder...')
            nowait_calls = []

            def nowait_invoke(endpoint, request):
                nowait_calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return active_snapshot
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True, 'scanState': nowait_active}
                raise AssertionError(request)

            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=nowait_invoke):
                nowait = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'scan-folders', '--no-wait'])
            self.assertTrue(nowait['ok'], nowait)
            self.assertEqual(nowait['state'], 'active')
            self.assertTrue(nowait['scanState']['active'])
            self.assertEqual([c.get('action', c.get('operation')) for c in nowait_calls],
                             ['snapshot', 'scanFolders'])

            # Cancelled, failed and failed-start keep their honest states/results.
            cancelled_state = state(False, 5, 5, 'Scan cancelled', 'Plugin scan cancelled')
            def cancelled_invoke(endpoint, request):
                calls = cancelled_invoke.calls
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 12, 'pluginScanFolders': ['folder-a'],
                            'pluginScan': cancelled_state if len(calls) > 2
                            else state(False, 4, 4)}
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 5, 4, 'Scanning 1 plugin folder...')}
                if request.get('action') == 'scanResult':
                    return {'ok': True, 'folders': ['folder-a'], 'scanState': cancelled_state,
                            'plugins': [], 'truncated': False,
                            'error': cancelled_state['error'],
                            'status': cancelled_state['status'], 'completedSerial': 5}
                raise AssertionError(request)

            cancelled_invoke.calls = []
            cancelled, cancelled_calls = run(directory, cancelled_invoke)
            self.assertFalse(cancelled['ok'], cancelled)
            self.assertEqual(cancelled['state'], 'cancelled')
            self.assertEqual(cancelled['error'], 'Plugin scan cancelled')
            self.assertEqual(sum(1 for c in cancelled_calls if c.get('action') == 'scanFolders'), 1)

            failed_state = state(False, 6, 6, 'Scan failed: Hosted plugin discovery failed',
                                 'Hosted plugin discovery failed')
            def failed_invoke(endpoint, request):
                calls = failed_invoke.calls
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 13, 'pluginScanFolders': ['folder-a'],
                            'pluginScan': failed_state if len(calls) > 2
                            else state(False, 5, 5)}
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 6, 5, 'Scanning 1 plugin folder...')}
                if request.get('action') == 'scanResult':
                    return {'ok': True, 'folders': ['folder-a'], 'scanState': failed_state,
                            'plugins': [], 'truncated': False,
                            'error': failed_state['error'],
                            'status': failed_state['status'], 'completedSerial': 6}
                raise AssertionError(request)

            failed_invoke.calls = []
            failed, failed_calls = run(directory, failed_invoke)
            self.assertFalse(failed['ok'], failed)
            self.assertEqual(failed['state'], 'failed')
            self.assertIn('Hosted plugin discovery failed', failed['error'])
            self.assertEqual(sum(1 for c in failed_calls if c.get('action') == 'scanFolders'), 1)

            def failed_start_invoke(endpoint, request):
                failed_start_invoke.calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 14, 'pluginScanFolders': [],
                            'pluginScan': state(False, 0, 0)}
                if request.get('action') == 'scanFolders':
                    return {'ok': False,
                            'error': 'Scan failed: could not start discovery worker'}
                raise AssertionError(request)

            failed_start_invoke.calls = []
            failed_start, start_calls = run(directory, failed_start_invoke)
            self.assertFalse(failed_start['ok'], failed_start)
            self.assertEqual(failed_start['state'], 'failed-start')
            self.assertEqual(len(start_calls), 2, start_calls)
            self.assertEqual(start_calls[1]['action'], 'scanFolders')

            def uncompleted_invoke(endpoint, request):
                uncompleted_invoke.calls.append(request)
                if request == {'operation': 'snapshot'}:
                    if len(uncompleted_invoke.calls) == 1:
                        return {'ok': True, 'generation': 15, 'pluginScanFolders': [],
                                'pluginScan': state(False, 0, 0)}
                    return {'ok': True, 'generation': 15, 'pluginScanFolders': [],
                            'pluginScan': state(False, 7, 6, 'Scanning 1 plugin folder...')}
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 7, 6, 'Scanning 1 plugin folder...')}
                raise AssertionError(request)

            uncompleted_invoke.calls = []
            uncompleted, uncompleted_calls = run(directory, uncompleted_invoke)
            self.assertFalse(uncompleted['ok'], uncompleted)
            self.assertEqual(uncompleted['state'], 'failed-start')
            self.assertEqual(sum(1 for c in uncompleted_calls if c.get('action') == 'scanFolders'), 1)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in uncompleted_calls))

    def test_plugin_folder_scan_avoids_second_scan_and_reports_stale_generation(self):
        def state(active=False, serial=0, completed=0, status='Idle', error=''):
            return {'active': active, 'status': status, 'serial': serial,
                    'completedSerial': completed, 'truncated': False, 'error': error,
                    'chooserOpen': False, 'chooserStatus': ''}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})

            # An already-active scan is reported without issuing a second start.
            calls = []
            active = state(True, 8, 7, 'Scanning 2 plugin folders...')
            def active_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 20, 'pluginScanFolders': ['folder-a'],
                            'pluginScan': active}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=active_invoke):
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'plugins', 'scan-folders'])
            self.assertFalse(refused['ok'], refused)
            self.assertEqual(refused['state'], 'active')
            self.assertEqual(refused['scanState'], active)
            self.assertEqual(refused['folders'], ['folder-a'])
            self.assertEqual(calls, [{'operation': 'snapshot'}])

            # A racing already-running rejection refreshes the active state and
            # still never sends a second scanFolders request.
            race_calls = []
            race_active = state(True, 9, 8, 'Scanning 1 plugin folder...')
            def race_invoke(endpoint_arg, request):
                race_calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 21, 'pluginScanFolders': [],
                            'pluginScan': state(False, 8, 8)}
                if request.get('action') == 'scanFolders':
                    return {'ok': False, 'error': 'A plugin scan is already running'}
                if request.get('action') == 'scanState':
                    return {'ok': True, 'folders': ['folder-a'], 'scanState': race_active}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=race_invoke):
                raced = API.main(['--root', directory, '--instance', 'healthy',
                                  'plugins', 'scan-folders'])
            self.assertFalse(raced['ok'], raced)
            self.assertEqual(raced['state'], 'active')
            self.assertEqual(raced['scanState'], race_active)
            self.assertEqual(sum(1 for c in race_calls if c.get('action') == 'scanFolders'), 1)
            self.assertEqual([c.get('action', c.get('operation')) for c in race_calls],
                             ['snapshot', 'scanFolders', 'scanState'])

            # Audio generation change while waiting is stale-generation, not completion.
            stale_calls = []
            def stale_invoke(endpoint_arg, request):
                stale_calls.append(request)
                if request == {'operation': 'snapshot'}:
                    if len(stale_calls) == 1:
                        return {'ok': True, 'generation': 30, 'pluginScanFolders': ['folder-a'],
                                'pluginScan': state(False, 1, 1)}
                    return {'ok': True, 'generation': 31, 'pluginScanFolders': ['folder-a'],
                            'pluginScan': state(True, 10, 1, 'Scanning 1 plugin folder...')}
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 10, 1, 'Scanning 1 plugin folder...')}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=stale_invoke), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                stale = API.main(['--root', directory, '--instance', 'healthy',
                                  'plugins', 'scan-folders'])
            self.assertFalse(stale['ok'], stale)
            self.assertEqual(stale['state'], 'stale-generation')
            self.assertEqual(stale['startedGeneration'], 30)
            self.assertEqual(stale['generation'], 31)
            self.assertEqual(sum(1 for c in stale_calls if c.get('action') == 'scanFolders'), 1)
            self.assertFalse(any(c.get('action') in ('scanResult', 'scanState') for c in stale_calls))

            # A replaced scan state (different serial) is stale too.
            serial_calls = []
            def serial_invoke(endpoint_arg, request):
                serial_calls.append(request)
                if request == {'operation': 'snapshot'}:
                    if len(serial_calls) == 1:
                        return {'ok': True, 'generation': 40, 'pluginScanFolders': [],
                                'pluginScan': state(False, 1, 1)}
                    return {'ok': True, 'generation': 40, 'pluginScanFolders': [],
                            'pluginScan': state(True, 12, 11, 'Scanning 1 plugin folder...')}
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 11, 10, 'Scanning 1 plugin folder...')}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=serial_invoke), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                replaced = API.main(['--root', directory, '--instance', 'healthy',
                                     'plugins', 'scan-folders'])
            self.assertFalse(replaced['ok'], replaced)
            self.assertEqual(replaced['state'], 'stale-generation')
            self.assertEqual(replaced['startedSerial'], 11)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in serial_calls))

            # A still-active scan at the timeout reports active honestly.
            timeout_calls = []
            def timeout_invoke(endpoint_arg, request):
                timeout_calls.append(request)
                if request == {'operation': 'snapshot'}:
                    if len(timeout_calls) == 1:
                        return {'ok': True, 'generation': 50, 'pluginScanFolders': [],
                                'pluginScan': state(False, 1, 1)}
                    return {'ok': True, 'generation': 50, 'pluginScanFolders': [],
                            'pluginScan': state(True, 13, 1, 'Scanning 1 plugin folder...')}
                if request.get('action') == 'scanFolders':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 13, 1, 'Scanning 1 plugin folder...')}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=timeout_invoke), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                timed = API.main(['--root', directory, '--instance', 'healthy',
                                  'plugins', 'scan-folders', '--timeout', '0'])
            self.assertFalse(timed['ok'], timed)
            self.assertEqual(timed['state'], 'active')
            self.assertTrue(timed['scanState']['active'])
            self.assertEqual(sum(1 for c in timeout_calls if c.get('action') == 'scanFolders'), 1)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in timeout_calls))

    def test_plugin_scan_explicit_path_async_uses_shared_wait_and_keeps_sync_default(self):
        def state(active=False, serial=0, completed=0, status='Idle', error=''):
            return {'active': active, 'status': status, 'serial': serial,
                    'completedSerial': completed, 'truncated': False, 'error': error,
                    'chooserOpen': False, 'chooserStatus': ''}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})

            # Default stays the existing synchronous discovery request.
            calls = []
            sync_reply = {'ok': True, 'plugins': [{'name': 'Sync', 'format': 'VST3'}],
                          'truncated': False, 'pluginLibrary': {'entries': []}}
            def sync_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 70}
                self.assertEqual(request.get('operation'), 'pluginLibrary')
                self.assertEqual(request.get('action'), 'scan')
                self.assertEqual(request.get('paths'), ['C:/sync'])
                self.assertNotIn('async', request)
                return dict(sync_reply)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=sync_invoke):
                sync = API.main(['--root', directory, '--instance', 'healthy',
                                 'plugins', 'scan', '--path', 'C:/sync'])
            self.assertEqual(sync, sync_reply)
            self.assertEqual(len(calls), 2, calls)
            self.assertEqual(calls[0], {'operation': 'snapshot'})
            self.assertEqual(calls[1]['generation'], 70)
            self.assertIsInstance(calls[1]['expiresAt'], int)

            # --timeout opts into the native async scan, waits via the shared
            # snapshot state and reads scanResult once after completion.
            completed = state(False, 5, 5, 'Scan complete: 2 plugins discovered')
            active = state(True, 5, 4, 'Scanning 2 plugin folders...')
            plugins = [{'name': 'A', 'format': 'VST3'}, {'name': 'B', 'format': 'LV2'}]
            calls = []
            snapshots = [0]
            def completed_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    snapshots[0] += 1
                    if snapshots[0] == 1:
                        return {'ok': True, 'generation': 71,
                                'pluginScanFolders': ['folder-a'],
                                'pluginScan': state(False, 0, 0)}
                    if snapshots[0] == 2:
                        return {'ok': True, 'generation': 71,
                                'pluginScanFolders': ['folder-a'], 'pluginScan': active}
                    return {'ok': True, 'generation': 71,
                            'pluginScanFolders': ['folder-a'], 'pluginScan': completed}
                if request.get('action') == 'scan':
                    self.assertEqual(request.get('async'), True)
                    self.assertEqual(request.get('paths'), ['C:/one', 'C:/two'])
                    self.assertEqual(request.get('generation'), 71)
                    self.assertIsInstance(request.get('expiresAt'), int)
                    return {'ok': True, 'scanning': True, 'scanState': active}
                if request.get('action') == 'scanResult':
                    return {'ok': True, 'folders': ['folder-a'], 'scanState': completed,
                            'plugins': plugins, 'truncated': False, 'error': '',
                            'status': completed['status'], 'completedSerial': 5}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=completed_invoke), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                waited = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'scan', '--path', 'C:/one',
                                   '--path', 'C:/two', '--timeout', '5'])
            self.assertTrue(waited['ok'], waited)
            self.assertEqual(waited['state'], 'completed')
            self.assertEqual(waited['plugins'], plugins)
            self.assertEqual(waited['scanState'], completed)
            self.assertEqual(waited['folders'], ['folder-a'])
            self.assertEqual([c.get('action', c.get('operation')) for c in calls],
                             ['snapshot', 'scan', 'snapshot', 'snapshot', 'scanResult'])
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)

            # --no-wait returns the accepted active state without polling or scanResult.
            nowait_active = state(True, 6, 5, 'Scanning 1 plugin folder...')
            nowait_calls = []
            def nowait_invoke(endpoint_arg, request):
                nowait_calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 72, 'pluginScanFolders': [],
                            'pluginScan': state(False, 5, 5)}
                self.assertEqual(request.get('action'), 'scan')
                self.assertEqual(request.get('async'), True)
                self.assertEqual(request.get('paths'), ['C:/one'])
                return {'ok': True, 'scanning': True, 'scanState': nowait_active}
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=nowait_invoke):
                nowait = API.main(['--root', directory, '--instance', 'healthy',
                                   'plugins', 'scan', '--path', 'C:/one', '--no-wait'])
            self.assertTrue(nowait['ok'], nowait)
            self.assertEqual(nowait['state'], 'active')
            self.assertEqual(nowait['scanState'], nowait_active)
            self.assertEqual([c.get('action', c.get('operation')) for c in nowait_calls],
                             ['snapshot', 'scan'])
            self.assertFalse(any(c.get('action') == 'scanResult' for c in nowait_calls))

            help_result = subprocess.run(
                [sys.executable, str(CLIENT), 'plugins', 'scan', '--help'],
                env=dict(os.environ, AION_CLI_DIR='invalid-relative-default'),
                capture_output=True, text=True)
            self.assertEqual(help_result.returncode, 0, help_result.stderr)
            self.assertIn('--no-wait', help_result.stdout)
            self.assertIn('--timeout', help_result.stdout)
            self.assertIn('asynchronous', help_result.stdout)

    def test_plugin_scan_explicit_path_async_reports_truthful_states_once(self):
        def state(active=False, serial=0, completed=0, status='Idle', error=''):
            return {'active': active, 'status': status, 'serial': serial,
                    'completedSerial': completed, 'truncated': False, 'error': error,
                    'chooserOpen': False, 'chooserStatus': ''}

        with tempfile.TemporaryDirectory() as directory:
            endpoint = (Path(directory), {'instance': 'healthy', 'token': 'valid-token'})

            def run_terminal(final_state, plugins, *options):
                calls = []
                started = state(True, final_state['serial'],
                                max(0, final_state['serial'] - 1),
                                'Scanning explicit plugin paths...')
                def invoke(endpoint_arg, request):
                    calls.append(request)
                    if request == {'operation': 'snapshot'}:
                        if len(calls) == 1:
                            return {'ok': True, 'generation': 60,
                                    'pluginScanFolders': [],
                                    'pluginScan': state(False, 0, 0)}
                        return {'ok': True, 'generation': 60,
                                'pluginScanFolders': [], 'pluginScan': final_state}
                    if request.get('action') == 'scan':
                        self.assertEqual(request.get('async'), True)
                        self.assertEqual(request.get('paths'), ['C:/explicit'])
                        return {'ok': True, 'scanning': True, 'scanState': started}
                    if request.get('action') == 'scanResult':
                        return {'ok': True, 'folders': [], 'scanState': final_state,
                                'plugins': plugins, 'truncated': False,
                                'error': final_state['error'],
                                'status': final_state['status'],
                                'completedSerial': final_state['completedSerial']}
                    raise AssertionError(request)
                with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                        mock.patch.object(API, 'invoke', side_effect=invoke), \
                        mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                    result = API.main(['--root', directory, '--instance', 'healthy',
                                       'plugins', 'scan', '--path', 'C:/explicit', *options])
                return result, calls

            warning = 'Inaccessible folder: C:/Users/jorge/Documents/Cancelled set/Plugins'
            completed_warning = state(False, 3, 3,
                'Scan complete: 0 plugins discovered (' + warning + ')', warning)
            completed, calls = run_terminal(completed_warning, [], '--timeout', '5')
            self.assertTrue(completed['ok'], completed)
            self.assertEqual(completed['state'], 'completed')
            self.assertEqual(completed['status'], completed_warning['status'])
            self.assertEqual(completed['error'], warning)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scanResult'), 1)

            cancelled_state = state(False, 5, 5, 'Scan cancelled', 'Plugin scan cancelled')
            cancelled, calls = run_terminal(
                cancelled_state, [{'name': 'Partial', 'format': 'LV2'}], '--timeout', '5')
            self.assertFalse(cancelled['ok'], cancelled)
            self.assertEqual(cancelled['state'], 'cancelled')
            self.assertEqual(cancelled['error'], 'Plugin scan cancelled')
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scanResult'), 1)

            failed_state = state(False, 6, 6, 'Scan failed: Hosted plugin discovery failed',
                                 'Hosted plugin discovery failed')
            failed, calls = run_terminal(failed_state, [], '--timeout', '5')
            self.assertFalse(failed['ok'], failed)
            self.assertEqual(failed['state'], 'failed')
            self.assertIn('Hosted plugin discovery failed', failed['error'])
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scanResult'), 1)

            uncompleted = state(False, 7, 6, 'Scanning explicit plugin paths...')
            failed_start, calls = run_terminal(uncompleted, [], '--timeout', '5')
            self.assertFalse(failed_start['ok'], failed_start)
            self.assertEqual(failed_start['state'], 'failed-start')
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in calls))

            still_active = state(True, 8, 7, 'Scanning explicit plugin paths...')
            timed, calls = run_terminal(still_active, [], '--timeout', '0')
            self.assertFalse(timed['ok'], timed)
            self.assertEqual(timed['state'], 'active')
            self.assertEqual(timed['scanState'], still_active)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in calls))

            # A snapshot already reporting an active scan starts nothing new.
            calls = []
            active_existing = state(True, 9, 8, 'Scanning 2 plugin folders...')
            def active_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 61,
                            'pluginScanFolders': ['folder-a'], 'pluginScan': active_existing}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=active_invoke):
                refused = API.main(['--root', directory, '--instance', 'healthy',
                                    'plugins', 'scan', '--path', 'C:/explicit', '--timeout', '5'])
            self.assertFalse(refused['ok'], refused)
            self.assertEqual(refused['state'], 'active')
            self.assertEqual(refused['scanState'], active_existing)
            self.assertEqual(refused['folders'], ['folder-a'])
            self.assertEqual(calls, [{'operation': 'snapshot'}])

            # A racing native already-running rejection refreshes state without a second start.
            calls = []
            race_active = state(True, 10, 9, 'Scanning explicit plugin paths...')
            def race_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    return {'ok': True, 'generation': 62, 'pluginScanFolders': [],
                            'pluginScan': state(False, 9, 9)}
                if request.get('action') == 'scan':
                    self.assertEqual(request.get('async'), True)
                    self.assertEqual(request.get('paths'), ['C:/explicit'])
                    return {'ok': False, 'error': 'A plugin scan is already running'}
                if request.get('action') == 'scanState':
                    return {'ok': True, 'folders': [], 'scanState': race_active}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=race_invoke):
                raced = API.main(['--root', directory, '--instance', 'healthy',
                                  'plugins', 'scan', '--path', 'C:/explicit', '--timeout', '5'])
            self.assertFalse(raced['ok'], raced)
            self.assertEqual(raced['state'], 'active')
            self.assertEqual(raced['scanState'], race_active)
            self.assertEqual([c.get('action', c.get('operation')) for c in calls],
                             ['snapshot', 'scan', 'scanState'])

            # Worker start failure and invalid explicit paths keep honest failed states.
            for error_text, expected_state in (
                    ('Scan failed: could not start discovery worker', 'failed-start'),
                    ('Invalid hosted discovery path', 'failed')):
                calls = []
                def start_fail_invoke(endpoint_arg, request, error_text=error_text):
                    calls.append(request)
                    if request == {'operation': 'snapshot'}:
                        return {'ok': True, 'generation': 63, 'pluginScanFolders': [],
                                'pluginScan': state(False, 0, 0)}
                    if request.get('action') == 'scan':
                        self.assertEqual(request.get('async'), True)
                        return {'ok': False, 'error': error_text}
                    raise AssertionError(request)
                with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                        mock.patch.object(API, 'invoke', side_effect=start_fail_invoke):
                    failed_start = API.main(['--root', directory, '--instance', 'healthy',
                                             'plugins', 'scan', '--path', 'C:/explicit',
                                             '--timeout', '5'])
                self.assertFalse(failed_start['ok'], failed_start)
                self.assertEqual(failed_start['state'], expected_state)
                self.assertEqual(failed_start['error'], error_text)
                self.assertEqual(len(calls), 2, calls)

            # Audio generation and scan serial replacements are stale, never completed.
            calls = []
            def stale_generation_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    if len(calls) == 1:
                        return {'ok': True, 'generation': 30, 'pluginScanFolders': [],
                                'pluginScan': state(False, 1, 1)}
                    return {'ok': True, 'generation': 31, 'pluginScanFolders': [],
                            'pluginScan': state(True, 11, 10,
                                                'Scanning explicit plugin paths...')}
                if request.get('action') == 'scan':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 11, 10,
                                               'Scanning explicit plugin paths...')}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=stale_generation_invoke), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                stale = API.main(['--root', directory, '--instance', 'healthy',
                                  'plugins', 'scan', '--path', 'C:/explicit', '--timeout', '5'])
            self.assertFalse(stale['ok'], stale)
            self.assertEqual(stale['state'], 'stale-generation')
            self.assertEqual(stale['startedGeneration'], 30)
            self.assertEqual(stale['generation'], 31)
            self.assertEqual(stale['scanState']['serial'], 11)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in calls))

            calls = []
            def stale_serial_invoke(endpoint_arg, request):
                calls.append(request)
                if request == {'operation': 'snapshot'}:
                    if len(calls) == 1:
                        return {'ok': True, 'generation': 40, 'pluginScanFolders': [],
                                'pluginScan': state(False, 1, 1)}
                    return {'ok': True, 'generation': 40, 'pluginScanFolders': [],
                            'pluginScan': state(True, 12, 11,
                                                'Scanning explicit plugin paths...')}
                if request.get('action') == 'scan':
                    return {'ok': True, 'scanning': True,
                            'scanState': state(True, 11, 10,
                                               'Scanning explicit plugin paths...')}
                raise AssertionError(request)
            with mock.patch.object(API, 'instances', return_value=[endpoint]), \
                    mock.patch.object(API, 'invoke', side_effect=stale_serial_invoke), \
                    mock.patch.object(API, 'PLUGIN_SCAN_POLL_SECONDS', 0):
                replaced = API.main(['--root', directory, '--instance', 'healthy',
                                     'plugins', 'scan', '--path', 'C:/explicit', '--timeout', '5'])
            self.assertFalse(replaced['ok'], replaced)
            self.assertEqual(replaced['state'], 'stale-generation')
            self.assertEqual(replaced['startedSerial'], 11)
            self.assertEqual(sum(1 for c in calls if c.get('action') == 'scan'), 1)
            self.assertFalse(any(c.get('action') == 'scanResult' for c in calls))

    def test_help_does_not_require_a_valid_runtime_environment(self):
        result = subprocess.run([sys.executable, str(CLIENT), '--help'],
                                env=dict(os.environ, AION_CLI_DIR='invalid-relative-default'),
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('--root', result.stdout)

    def test_invalid_default_still_fails_without_an_explicit_root(self):
        result = subprocess.run([sys.executable, str(CLIENT), 'instances'],
                                env=dict(os.environ, AION_CLI_DIR='invalid-relative-default'),
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn('absolute directory', json.loads(result.stderr)['error'])


if __name__ == '__main__':
    unittest.main()
