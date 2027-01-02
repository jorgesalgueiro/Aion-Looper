#!/usr/bin/env python3
"""Portable CLI contract for the REAPER single-loop export request.

No running app, audio device or REAPER install is needed. The test imports the
development client, replaces discovery/invoke with deterministic responders and
checks exactly the request the native command receives plus the terminal polling
rules. The native processor/format behavior is covered separately in
tests/ReaperExportTests.cpp.
"""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

CLIENT = Path(__file__).resolve().parents[1] / 'tools' / 'aion.py'
SPEC = importlib.util.spec_from_file_location('aion_reaper_export_cli', CLIENT)
API = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(API)


class ReaperExportCliTests(unittest.TestCase):
    def setUp(self):
        # Native paths are absolute on every platform: a Windows-style "C:/..."
        # path is relative on POSIX and must not leak into these CLI contracts.
        temporary = tempfile.TemporaryDirectory(prefix='aion-reaper-cli-')
        self.addCleanup(temporary.cleanup)
        self.output = Path(temporary.name).resolve() / 'reaper-out'

    def run_main(self, args, replies):
        requests = []
        endpoint = (Path('/fixture-endpoint'), {'instance': 'fixture', 'token': 't'})
        def invoke(_endpoint, request):
            requests.append(request)
            if not replies:
                raise AssertionError('unexpected extra invoke: %r' % (request,))
            return replies.pop(0)
        with mock.patch.object(API, 'default_root', return_value=Path('/fixture-root')), \
             mock.patch.object(API, 'instances', return_value=[endpoint]), \
             mock.patch.object(API, 'invoke', side_effect=invoke):
            result = API.main(args)
        self.assertEqual(replies, [])
        return result, requests

    def test_directory_request_and_saved_terminal(self):
        output = self.output
        project = str(output / 'loop-01-Name.rpp')
        media = str(output / 'loop-01-Name.wav')
        result, requests = self.run_main(
            ['reaper', 'export', '1', '--output', str(output)],
            [
                {'ok': True, 'generation': 7},
                {'ok': True, 'queued': True, 'requestId': 3},
                {'ok': True, 'generation': 7, 'reaperExportRequest': 3,
                 'reaperExportBusy': False, 'reaperExportState': 'saved',
                 'reaperExportStatus': 'REAPER project saved: loop-01-Name.rpp',
                 'reaperExportProjectPath': project,
                 'reaperExportMediaPath': media},
            ])
        self.assertTrue(result['ok'])
        self.assertTrue(result['exported'])
        self.assertFalse(result['queued'])
        self.assertEqual(result['project'], project)
        self.assertEqual(result['media'], media)
        self.assertEqual(requests[0], {'operation': 'snapshot'})
        self.assertEqual(requests[1]['operation'], 'reaperExport')
        self.assertEqual(requests[1]['track'], 0)
        self.assertEqual(requests[1]['output'], str(output))
        self.assertEqual(requests[1]['generation'], 7)
        self.assertGreater(requests[1]['expiresAt'], 0)
        self.assertEqual(requests[2], {'operation': 'snapshot'})

    def test_explicit_rpp_path_and_one_based_cli_track(self):
        output = self.output / 'Custom Name.rpp'
        result, requests = self.run_main(
            ['reaper', 'export', '20', '--output', str(output)],
            [
                {'ok': True, 'generation': 11},
                {'ok': True, 'queued': True, 'requestId': 8},
                {'ok': True, 'generation': 11, 'reaperExportRequest': 8,
                 'reaperExportBusy': False, 'reaperExportState': 'saved',
                 'reaperExportStatus': 'saved',
                 'reaperExportProjectPath': str(output),
                 'reaperExportMediaPath': str(output.with_suffix('.wav'))},
            ])
        self.assertTrue(result['exported'])
        self.assertEqual(requests[1]['track'], 19)
        self.assertEqual(requests[1]['output'], str(output))

    def test_failed_terminal_is_not_exported(self):
        result, _ = self.run_main(
            ['reaper', 'export', '2', '--output', str(self.output)],
            [
                {'ok': True, 'generation': 4},
                {'ok': True, 'queued': True, 'requestId': 1},
                {'ok': True, 'generation': 4, 'reaperExportRequest': 1,
                 'reaperExportBusy': False, 'reaperExportState': 'failed',
                 'reaperExportStatus': 'REAPER export refused: loop is not committed and stopped'},
            ])
        self.assertFalse(result['ok'])
        self.assertFalse(result['exported'])
        self.assertIn('not committed and stopped', result['error'])

    def test_superseded_request_is_rejected(self):
        result, _ = self.run_main(
            ['reaper', 'export', '1', '--output', str(self.output)],
            [
                {'ok': True, 'generation': 4},
                {'ok': True, 'queued': True, 'requestId': 1},
                {'ok': True, 'generation': 4, 'reaperExportRequest': 2,
                 'reaperExportBusy': True, 'reaperExportState': 'preparing'},
            ])
        self.assertFalse(result['ok'])
        self.assertIn('superseded', result['error'])

    def test_relative_output_is_rejected_before_any_request(self):
        with mock.patch.object(API, 'default_root', return_value=Path('C:/fixture-root')), \
             mock.patch.object(API, 'instances',
                               return_value=[(Path('C:/endpoint'), {'instance': 'x'})]), \
             mock.patch.object(API, 'invoke') as invoke:
            with self.assertRaises(ValueError):
                API.main(['reaper', 'export', '1', '--output', 'relative'])
            invoke.assert_not_called()

    def test_json_shape_is_serializable(self):
        # The default JSON writer must not encounter NaN/inf from this command.
        request = {'operation': 'reaperExport', 'track': 0, 'output': str(self.output / 'x'),
                   'generation': 1, 'expiresAt': 1}
        self.assertEqual(json.loads(json.dumps(request, allow_nan=False)), request)

    def test_performance_request_and_saved_terminal(self):
        output = self.output
        project = str(output / 'performance.rpp')
        media = [str(output / 'loop-01-Name.wav'), str(output / 'loop-03-Other.wav')]
        result, requests = self.run_main(
            ['reaper', 'export-performance', '--output', str(output)],
            [
                {'ok': True, 'generation': 7},
                {'ok': True, 'queued': True, 'requestId': 5},
                {'ok': True, 'generation': 7, 'reaperExportRequest': 5,
                 'reaperExportBusy': False, 'reaperExportState': 'saved',
                 'reaperExportStatus': 'REAPER performance project saved: performance.rpp',
                 'reaperExportProjectPath': project,
                 'reaperExportMediaPaths': media},
            ])
        self.assertTrue(result['ok'])
        self.assertTrue(result['exported'])
        self.assertFalse(result['queued'])
        self.assertEqual(result['project'], project)
        self.assertEqual(result['media'], media)
        self.assertEqual(requests[0], {'operation': 'snapshot'})
        self.assertEqual(requests[1]['operation'], 'reaperExportPerformance')
        self.assertNotIn('track', requests[1])
        self.assertEqual(requests[1]['output'], str(output))
        self.assertEqual(requests[1]['generation'], 7)
        self.assertGreater(requests[1]['expiresAt'], 0)
        self.assertEqual(requests[2], {'operation': 'snapshot'})

    def test_performance_failed_terminal_is_not_exported(self):
        result, requests = self.run_main(
            ['reaper', 'export-performance', '--output', str(self.output)],
            [
                {'ok': True, 'generation': 4},
                {'ok': True, 'queued': True, 'requestId': 2},
                {'ok': True, 'generation': 4, 'reaperExportRequest': 2,
                 'reaperExportBusy': False, 'reaperExportState': 'failed',
                 'reaperExportStatus': 'REAPER export refused: loop 3: loop is playing; stop it before export'},
            ])
        self.assertFalse(result['ok'])
        self.assertFalse(result['exported'])
        self.assertIn('loop is playing', result['error'])
        self.assertEqual(requests[1]['operation'], 'reaperExportPerformance')

    def test_performance_relative_output_is_rejected_before_any_request(self):
        with mock.patch.object(API, 'default_root', return_value=Path('C:/fixture-root')), \
             mock.patch.object(API, 'instances',
                               return_value=[(Path('C:/endpoint'), {'instance': 'x'})]), \
             mock.patch.object(API, 'invoke') as invoke:
            with self.assertRaises(ValueError):
                API.main(['reaper', 'export-performance', '--output', 'relative'])
            invoke.assert_not_called()

    def test_master_request_and_saved_terminal(self):
        output = self.output
        project = str(output / 'master-performance.rpp')
        media = [str(output / 'master-performance.wav'),
                 str(output / 'master-performance.input0-dry.wav'),
                 str(output / 'master-performance.input0-wet.wav')]
        result, requests = self.run_main(
            ['reaper', 'export-master', '--output', str(output)],
            [
                {'ok': True, 'generation': 9},
                {'ok': True, 'queued': True, 'requestId': 6},
                {'ok': True, 'generation': 9, 'reaperExportRequest': 6,
                 'reaperExportBusy': False, 'reaperExportState': 'saved',
                 'reaperExportStatus': 'REAPER master performance project saved: master-performance.rpp',
                 'reaperExportProjectPath': project,
                 'reaperExportMediaPaths': media},
            ])
        self.assertTrue(result['ok'])
        self.assertTrue(result['exported'])
        self.assertFalse(result['queued'])
        self.assertEqual(result['project'], project)
        self.assertEqual(result['media'], media)
        self.assertEqual(requests[0], {'operation': 'snapshot'})
        self.assertEqual(requests[1]['operation'], 'reaperExportMaster')
        self.assertNotIn('track', requests[1])
        self.assertEqual(requests[1]['output'], str(output))
        self.assertEqual(requests[1]['overwrite'], False)
        self.assertEqual(requests[1]['generation'], 9)
        self.assertGreater(requests[1]['expiresAt'], 0)
        self.assertEqual(requests[2], {'operation': 'snapshot'})

    def test_master_explicit_rpp_and_overwrite(self):
        output = self.output / 'Custom Stems.rpp'
        result, requests = self.run_main(
            ['reaper', 'export-master', '--output', str(output), '--overwrite'],
            [
                {'ok': True, 'generation': 12},
                {'ok': True, 'queued': True, 'requestId': 7},
                {'ok': True, 'generation': 12, 'reaperExportRequest': 7,
                 'reaperExportBusy': False, 'reaperExportState': 'saved',
                 'reaperExportStatus': 'saved',
                 'reaperExportProjectPath': str(output),
                 'reaperExportMediaPaths': [str(self.output / 'Custom Stems.wav')]},
            ])
        self.assertTrue(result['exported'])
        self.assertEqual(requests[1]['operation'], 'reaperExportMaster')
        self.assertEqual(requests[1]['output'], str(output))
        self.assertEqual(requests[1]['overwrite'], True)
        self.assertEqual(requests[1]['generation'], 12)

    def test_master_failed_terminal_is_not_exported(self):
        result, requests = self.run_main(
            ['reaper', 'export-master', '--output', str(self.output)],
            [
                {'ok': True, 'generation': 4},
                {'ok': True, 'queued': True, 'requestId': 3},
                {'ok': True, 'generation': 4, 'reaperExportRequest': 3,
                 'reaperExportBusy': False, 'reaperExportState': 'failed',
                 'reaperExportStatus': 'REAPER export refused: no completed saved RECORD MASTER take is available'},
            ])
        self.assertFalse(result['ok'])
        self.assertFalse(result['exported'])
        self.assertIn('no completed saved RECORD MASTER', result['error'])
        self.assertEqual(requests[1]['operation'], 'reaperExportMaster')

    def test_master_relative_output_is_rejected_before_any_request(self):
        with mock.patch.object(API, 'default_root', return_value=Path('C:/fixture-root')), \
             mock.patch.object(API, 'instances',
                               return_value=[(Path('C:/endpoint'), {'instance': 'x'})]), \
             mock.patch.object(API, 'invoke') as invoke:
            with self.assertRaises(ValueError):
                API.main(['reaper', 'export-master', '--output', 'relative'])
            invoke.assert_not_called()


if __name__ == '__main__':
    unittest.main()
