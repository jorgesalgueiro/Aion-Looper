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
