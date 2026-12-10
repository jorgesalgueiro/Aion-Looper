#!/usr/bin/env python3
"""Independent D2b28 .aionp archive inspection (stdlib only).

Usage: ProjectSaveCliTests.py ARCHIVE
Validates the version-1 container, exactly 20 ordered track records, UTF-8
names, SHA-256 hashes, state size, and float32 WAV headers/frame counts. This
is deliberately independent of the C++ writer; it does not start audio.
"""
import hashlib
import json
import struct
import sys
import zipfile


def fail(message):
    print('FAIL: ' + message, file=sys.stderr)
    raise SystemExit(1)


def main():
    if len(sys.argv) != 2:
        fail('usage: ProjectSaveCliTests.py ARCHIVE')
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
