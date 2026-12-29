#!/usr/bin/env python3
"""External CLI contract for spectral freeze status/start/stop/clear.

Runs tools/aion.py as a separate process against an isolated fake mailbox
directory implementing the same endpoint/request/response JSON boundary as
LocalCommandServer. This exercises real argument parsing, request fields,
pending-to-settled waits, final receipts and process exit codes without an
audio device or UI.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest

CLIENT = Path(__file__).resolve().parents[1] / 'tools' / 'aion.py'


def freeze_status(**overrides):
    status = {
        'modelActive': False, 'active': False, 'pending': False,
        'fading': False, 'morphing': False, 'morphRemaining': 0,
        'failed': False, 'installations': 0, 'adoptedFrame': 0,
        'rejected': 0, 'failedCount': 0, 'fenceSerial': 0,
        'fenceApplied': 0, 'error': '', 'closed': False,
    }
    status.update(overrides)
    return status


def transient_replace_error(error):
    if isinstance(error, PermissionError):
        return True
    return (isinstance(error, OSError)
            and getattr(error, 'winerror', None) in (5, 32, 33))


class FakeMailbox:
    def __init__(self, root, responses, timeout=12):
        self.instance = 'freeze-cli-fixture'
        self.directory = root / self.instance
        self.directory.mkdir(parents=True)
        (self.directory / 'endpoint.json').write_text(json.dumps({
            'protocol': 1, 'instance': self.instance, 'token': 'fixture-token',
        }), encoding='utf-8')
        self.responses = list(responses)
        self.requests = []
        self.error = None
        self._handled = None
        self._request_signature_seen = None
        self._stop = threading.Event()
        self._deadline = time.monotonic() + timeout
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def start(self):
        self._thread.start()
        return self

    def _publish(self, response, request_id):
        temporary = self.directory / ('response-%s.tmp' % request_id)
        destination = self.directory / 'response.json'
        deadline = time.monotonic() + 1.0
        try:
            temporary.write_text(json.dumps(response), encoding='utf-8')
            while True:
                try:
                    os.replace(temporary, destination)
                    return
                except OSError as error:
                    if not transient_replace_error(error) or time.monotonic() >= deadline:
                        raise
                    time.sleep(.005)
        finally:
            temporary.unlink(missing_ok=True)

    def _serve(self):
        try:
            self._serve_requests()
        except Exception as error:
            if self.error is None:
                self.error = error

    def _request_signature(self, request_path):
        # scandir metadata uses the directory entry without holding request.json
        # open, unlike open()/stat(), which would block the CLI's atomic replace.
        try:
            with os.scandir(self.directory) as entries:
                for entry in entries:
                    if entry.name == request_path.name:
                        info = entry.stat()
                        return (info.st_ino, info.st_mtime_ns, info.st_size)
        except OSError:
            pass
        return None

    def _serve_requests(self):
        request_path = self.directory / 'request.json'
        while not self._stop.is_set():
            if time.monotonic() > self._deadline:
                self.error = RuntimeError('fake mailbox timed out waiting for CLI request')
                return
            # Only open request.json after its metadata changes so CLI atomic
            # replacement cannot race an active read handle on Windows.
            signature = self._request_signature(request_path)
            if signature is None or signature == self._request_signature_seen:
                time.sleep(.005)
                continue
            try:
                packet = json.loads(request_path.read_text(encoding='utf-8'))
            except (OSError, ValueError):
                time.sleep(.005)
                continue
            self._request_signature_seen = signature
            if packet.get('id') == self._handled:
                time.sleep(.002)
                continue
            self._handled = packet.get('id')
            self.requests.append(packet)
            if not self.responses:
                self.error = AssertionError('unexpected CLI request: %r' % (packet,))
                return
            expected, result = self.responses.pop(0)
            request = packet.get('request')
            if not isinstance(request, dict):
                self.error = AssertionError('invalid CLI request packet: %r' % (packet,))
                return
            for key, value in expected.items():
                if request.get(key) != value:
                    self.error = AssertionError(
                        'request field %s: expected %r, got %r in %r'
                        % (key, value, request.get(key), request))
                    return
            response = {'protocol': 1, 'id': packet['id'], 'result': result}
            self._publish(response, packet['id'])
            if not self.responses:
                return

    def finish(self):
        self._stop.set()
        self._thread.join(timeout=2)
        if self._thread.is_alive():
            raise AssertionError('fake mailbox server thread did not stop')
        if self.error is not None:
            raise self.error
        if self.responses:
            raise AssertionError('CLI did not consume %d expected replies' % len(self.responses))


class FreezeCliTests(unittest.TestCase):
    def run_cli(self, args, responses, expected_code=0):
        with tempfile.TemporaryDirectory(prefix='aion-freeze-cli-') as temporary:
            root = Path(temporary)
            mailbox = FakeMailbox(root, responses).start()
            proc = subprocess.run(
                [sys.executable, str(CLIENT), '--root', str(root),
                 '--instance', mailbox.instance, *args],
                capture_output=True, text=True, timeout=10)
            mailbox.finish()
            self.assertEqual(proc.returncode, expected_code, (args, proc.stdout, proc.stderr))
            self.assertTrue(proc.stdout.strip(), (args, proc.stderr))
            return json.loads(proc.stdout), [p['request'] for p in mailbox.requests]

    def test_status_and_invalid_requests(self):
        status = freeze_status()
        model = {'active': False, 'source': 'none', 'sourceTrack': -1,
                 'regionStart': 0, 'originalPitch': True, 'scale': 0,
                 'midiNote': 60.0, 'morphMs': 0}
        snapshot = {'ok': True, 'generation': 7, 'droneFreezeStatus': status,
                    'drones': [{'freeze': model}]}
        receipt, requests = self.run_cli(
            ['drone', 'freeze', 'status', '0'],
            [({'operation': 'snapshot'}, snapshot)])
        self.assertTrue(receipt['ok'], receipt)
        self.assertEqual(receipt['command'], 'drone freeze status')
        self.assertEqual(receipt['generation'], 7)
        self.assertEqual(receipt['droneFreezeStatus'], status)
        self.assertEqual(receipt['freeze'], model)
        self.assertEqual(requests, [{'operation': 'snapshot'}])

        receipt, _ = self.run_cli(
            ['drone', 'freeze', 'status', '999'],
            [({'operation': 'snapshot'}, snapshot)], expected_code=1)
        self.assertFalse(receipt['ok'])
        self.assertEqual(receipt['error'], 'Drone id outside the current inventory')

        receipt, requests = self.run_cli(
            ['drone', 'freeze', 'start', '1', '--source', 'loop', '--source-track', '0'],
            [({'operation': 'snapshot'}, snapshot)], expected_code=1)
        self.assertFalse(receipt['ok'])
        self.assertEqual(receipt['error'], 'Spectral freeze is available on DroneId 0 only')
        self.assertEqual(requests, [{'operation': 'snapshot'}])

        receipt, requests = self.run_cli(
            ['drone', 'freeze', 'start', '0', '--source', 'loop', '--source-track', '99'],
            [({'operation': 'snapshot'}, snapshot),
             ({'operation': 'drone', 'action': 'freezeStart', 'id': 0, 'sourceTrack': 99},
              {'ok': False, 'error': 'Freeze source track is outside the inventory'})],
            expected_code=1)
        self.assertFalse(receipt['ok'])
        self.assertEqual(receipt['error'], 'Freeze source track is outside the inventory')
        self.assertEqual(len(requests), 2)

    def test_start_waits_for_settled_receipt_without_stale_pending(self):
        initial = {'ok': True, 'generation': 7, 'droneFreezeStatus': freeze_status(),
                   'drones': [{'freeze': {'active': False}}]}
        admission = {'ok': True, 'queued': True, 'pending': True,
                     'source': 'loop', 'sourceTrack': 0, 'regionStart': 0,
                     'originalPitch': True, 'scale': 0, 'midiNote': 60.0, 'morphMs': 0}
        pending = freeze_status(modelActive=True, active=False, pending=True)
        settled = freeze_status(modelActive=True, active=True, pending=False,
                                installations=1, adoptedFrame=545984,
                                fenceSerial=1, fenceApplied=1)
        receipt, requests = self.run_cli(
            ['drone', 'freeze', 'start', '0', '--source', 'loop', '--source-track', '0',
             '--region-start', '0', '--original-pitch', '--morph-ms', '0'],
            [({'operation': 'snapshot'}, initial),
             ({'operation': 'drone', 'action': 'freezeStart', 'id': 0, 'source': 'loop',
               'sourceTrack': 0, 'regionStart': 0, 'originalPitch': True, 'morphMs': 0,
               'generation': 7}, admission),
             ({'operation': 'snapshot'}, {'ok': True, 'generation': 7,
                                          'droneFreezeStatus': pending}),
             ({'operation': 'snapshot'}, {'ok': True, 'generation': 7,
                                          'droneFreezeStatus': settled})])
        self.assertIs(receipt['ok'], True)
        self.assertIs(receipt['applied'], True)
        self.assertIs(receipt['queued'], False)
        self.assertIn('pending', receipt)
        self.assertIs(receipt['pending'], False)
        self.assertEqual(receipt['source'], 'loop')
        self.assertEqual(receipt['sourceTrack'], 0)
        self.assertEqual(receipt['regionStart'], 0)
        self.assertIs(receipt['originalPitch'], True)
        self.assertEqual(receipt['scale'], 0)
        self.assertEqual(receipt['midiNote'], 60.0)
        self.assertEqual(receipt['morphMs'], 0)
        self.assertEqual(receipt['droneFreezeStatus'], settled)
        self.assertEqual([r['operation'] for r in requests], ['snapshot', 'drone', 'snapshot', 'snapshot'])
        self.assertGreater(requests[1]['expiresAt'], 0)

    def test_sampler_start_receipt_fields_and_settled_pending(self):
        initial = {'ok': True, 'generation': 11, 'droneFreezeStatus': freeze_status(),
                   'drones': [{'freeze': {'active': False}}]}
        admission = {'ok': True, 'queued': True, 'pending': True,
                     'source': 'sampler', 'sourceTrack': 0, 'regionStart': 0,
                     'originalPitch': False, 'scale': 21, 'midiNote': 69.0, 'morphMs': 0}
        settled = freeze_status(modelActive=True, active=True, pending=False,
                                installations=2, adoptedFrame=1259712,
                                fenceSerial=2, fenceApplied=2)
        receipt, requests = self.run_cli(
            ['drone', 'freeze', 'start', '0', '--source', 'sampler', '--source-track', '0',
             '--region-start', '0', '--scale', '21', '--midi-note', '69', '--morph-ms', '0'],
            [({'operation': 'snapshot'}, initial),
             ({'operation': 'drone', 'action': 'freezeStart', 'id': 0, 'source': 'sampler',
               'sourceTrack': 0, 'originalPitch': False, 'scale': 21, 'midiNote': 69.0,
               'morphMs': 0, 'generation': 11}, admission),
             ({'operation': 'snapshot'}, {'ok': True, 'generation': 11,
                                          'droneFreezeStatus': settled})])
        self.assertIs(receipt['ok'], True)
        self.assertIs(receipt['applied'], True)
        self.assertIs(receipt['queued'], False)
        self.assertIs(receipt['pending'], False)
        self.assertEqual(receipt['source'], 'sampler')
        self.assertEqual(receipt['sourceTrack'], 0)
        self.assertIs(receipt['originalPitch'], False)
        self.assertEqual(receipt['scale'], 21)
        self.assertEqual(receipt['midiNote'], 69.0)
        self.assertEqual(receipt['droneFreezeStatus'], settled)
        self.assertEqual(requests[1]['action'], 'freezeStart')

    def test_stop_and_clear_settle_inactive(self):
        for action, native_action in (('stop', 'freezeStop'), ('clear', 'freezeClear')):
            with self.subTest(action=action):
                initial = {'ok': True, 'generation': 9, 'droneFreezeStatus': freeze_status(),
                           'drones': [{'freeze': {'active': True}}]}
                settled = freeze_status(active=False, pending=False, installations=3)
                receipt, requests = self.run_cli(
                    ['drone', 'freeze', action, '0'],
                    [({'operation': 'snapshot'}, initial),
                     ({'operation': 'drone', 'action': native_action, 'id': 0,
                       'generation': 9}, {'ok': True, 'active': False, 'pending': False}),
                     ({'operation': 'snapshot'}, {'ok': True, 'generation': 9,
                                                  'droneFreezeStatus': settled})])
                self.assertIs(receipt['ok'], True)
                self.assertIs(receipt['applied'], True)
                self.assertIs(receipt['queued'], False)
                self.assertIs(receipt['pending'], False)
                self.assertIs(receipt['active'], False)
                self.assertEqual(receipt['droneFreezeStatus'], settled)
                self.assertEqual(requests[1]['action'], native_action)
                self.assertGreater(requests[1]['expiresAt'], 0)

    def test_failed_start_keeps_error_outcome(self):
        initial = {'ok': True, 'generation': 7, 'droneFreezeStatus': freeze_status(),
                   'drones': [{}]}
        admission = {'ok': True, 'queued': True, 'pending': True, 'source': 'loop',
                     'sourceTrack': 0, 'regionStart': 0, 'originalPitch': True,
                     'scale': 0, 'midiNote': 60.0, 'morphMs': 0}
        failed = freeze_status(pending=False, failed=True,
                               error='Freeze preparation failed (silent or unsupported capture)')
        receipt, _ = self.run_cli(
            ['drone', 'freeze', 'start', '0', '--source', 'loop', '--source-track', '0'],
            [({'operation': 'snapshot'}, initial),
             ({'operation': 'drone', 'action': 'freezeStart', 'id': 0}, admission),
             ({'operation': 'snapshot'}, {'ok': True, 'generation': 7,
                                          'droneFreezeStatus': failed})],
            expected_code=1)
        self.assertIs(receipt['ok'], False)
        self.assertIs(receipt['applied'], False)
        self.assertEqual(receipt['error'], failed['error'])
        self.assertEqual(receipt['droneFreezeStatus'], failed)

    def test_invalid_source_choice_rejected_by_argument_parser(self):
        proc = subprocess.run(
            [sys.executable, str(CLIENT), 'drone', 'freeze', 'start', '0',
             '--source', 'bogus', '--source-track', '0'],
            capture_output=True, text=True, timeout=10)
        self.assertEqual(proc.returncode, 2)
        self.assertIn('invalid choice', proc.stderr)


if __name__ == '__main__':
    unittest.main(verbosity=2)
