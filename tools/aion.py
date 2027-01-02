#!/usr/bin/env python3
"""Development CLI for the running Aion-Looper Standalone (Python stdlib only)."""
import argparse
from array import array
import base64
import binascii
import contextlib
import gzip
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import time
import uuid
import zipfile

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
LEGACY_LOOP_KEYS = (
    'id', 'name', 'state', 'duration', 'volume', 'muted', 'pan',
    'playbackRate', 'feedback', 'startDelay', 'signalChain', 'effects',
    'activePresets', 'originalBpm', 'dynamicRecorded', 'params',
    'audioWavBase64')
LEGACY_DEFAULT_SIGNAL_CHAIN = 'QCATFODBVKZG'
LEGACY_DEFAULT_SAMPLE_RATE = 48000
# Native project inspect/open accepts only this integer range (Processor.cpp).
LEGACY_MIN_SAMPLE_RATE = 8000
LEGACY_MAX_SAMPLE_RATE = 384000
# aion::LoopBank::defaultFrames: 64 MiB of stereo float32 storage.
MAX_PROJECT_FRAMES = (64 * 1024 * 1024) // 8
# aion::LoopBank shares one pool of 2048 4096-frame blocks across all 20 tracks
# (LoopBank.h: blockFrames/maxBlocks) and prepareProjectOpen refuses the whole
# document when the summed ceil(length/blockFrames) exceeds it. The per-loop
# frame limit above does not imply this shared-pool capacity.
LEGACY_POOL_BLOCK_FRAMES = 4096
LEGACY_POOL_MAX_BLOCKS = 2048
MAX_PROJECT_STATE = 1024 * 1024
# Native v1 project state scaffold captured from a fresh default session. The
# importer replaces every APVTS value and the complete MIDI block before use;
# all effect banks remain at their exact native defaults. Keeping the native
# scaffold verbatim avoids inventing a second, drifting state schema here.
LEGACY_DEFAULT_STATE_B64 = (
    'H4sIAAAAAAACCu1dXW/buBL9K4bft9ZIoj6AJIts+oHF3dzbNt0+9E21lVioLbmSnG3y6y9J+UOHrhsaWAOSMH4yJZI6c8Y8'
    'M6Qo+eL3H8vF6DEtq6zIL8f0yhmP0nxazLL84XL896e3v0Xj369GF9fy9F2d1OnVxfvrj9e3o2x2OU7WdfF+kTxd39dp+TGd'
    'FuVsPHpMFuu06WnSrjwt1nn9Z369nmXFrpZzpNbnrFoni+OdZflqXd8WeVYX5fHOlkklgb1LsvwXddK6LPJimb7Jk6+LdGZR'
    '83OxWC/TVkWBFaunfPpHUla7Gq7Zla6xWu7tc52fVXmd7oH7P6twW8zSX1/lv+ul2cVtNsvu0rqWHq6kr7XV0opx61fgyR/B'
    '909lMv2mT3zNcvV7cOQZX+yKpIrxrujKovB2RU8Vw13Rl8WAdkWhivuuAlXcdxXKYrjvKlLFfVexLEb7rshpYySCkgslD0o+'
    'lASUAiiFUIqgFLdLLmBxAYsLWFzA4gIWF7C4gMUFLC5gcQGLp9wV7Tn2lL+iPcmecljcchgg8gCRB4g8QOQBIg8QeYDIB3Z8'
    'YMcHdnzA4gMWH7D4gMUHLD5g8QGLACwCsAjAIgCLACwCsAjAIgCLACwCsASAJQAsAWAJAEsAWALAEgCWALAEgCUALCFgCQFL'
    'CFhCwBIClhCwhIAlBCwhYAkBSwRYIsASAZYIsESAJQIsEWCJAEsEWCLAEgOWGLDEgCUGLDFgiQFLDFhiwBIDlhiwkIOS56Dm'
    'OSh6Dqqeg7LnoO45KHwOKp+D0ucgKlOIEZUhxYYWG2JsqLEhx4YeG4KMikwoyeQa8QFRoSoTyjKhLhMKM6EyE0ozoTaTh6g8'
    'ROUZYQtRoTQTajOhOBOqM6E8E+ozoUATKjShRJNvRFNEhSpNKNOEOk0o1IRKTSjVhFpNKNaEak3CCPKICgWbULEJJZtQswlF'
    'm1C1CWWbULcJhZsCI/dAVKjdhOJNqN6E8k2o34QCTqjghBJOqOEUGikRompkXCaXfxXF6s13mbtnzzKbbKWU46uLNx9G9S6n'
    'bCeeqzKt0lp/XUzflul3mcyqhHi0qJqSVLymqHL5JjUfrWh3blOGkx/Ut9AJ5VlH8hAEcijIHHLlNq3EppHbbuQea+QZl/La'
    'rbxjrfytKZtWfruVf6yVaFr521ai3UocaxU0raJtq6DdKjjSal7tyNAV521+59M9/M3sZO9AYgf224EuO7DfDvTYgf12oM8O'
    '7LcDBTuw3w4M2IH9dmDIDuy3AyN2YL8dGLMDez6R56WYvnuQ12L67kFejOm7B3k1pu8e5OWYvnuQ12P67kFekOm7B3lFpu8e'
    '5CWZvnuQ12R66cEJbp1pttLcFEvlv6ow99LcvLyVpp7L7/NiIU/8RoG6apnUWdHsAx99y1O18VyjSeq66euV48TNJwwDP3JF'
    'JKemZbpIk0pvdCdljPyIOHD8QO0Ff9A2qa3no2X2Y7dT/+bljSKdgOd2G57XbXh+t+GJbsMLug0v7Da8qNvw4o7LctfDRsfj'
    'BnU8cFDHIwd1PHRQx2MHdTx4UMejB3U8fFA348fEmJM0k5TXZfaYGvMT/fCofgrVkaVZVtVFKVHmx6xKlurBXzUzU9es5slq'
    '82TtqC7ydD9je9TP3qpTEUIr5OVnCsixK+iTMm9QvTR9Bgd9xtjn/fr5+Vh3DUO+eKWfgkiqzcSu6dk76FkYRGp+2jQR02RD'
    'k8s02dDkMU02NPlMkw1NgmmyoSlgmmxoCpkmG5oipsmGpphpskovOQ2344nzcDueOBG344kzcTueOBW344lzcTueOBm344mz'
    'cTueOB2344nz8V/wNNkvlzdL53fZQ54sbuayd3ODjzrW2uRTlLO0vBx/uLn+9PZ/r//4/J8v7/Qdg3Y1sqvm2lXz7Kr5dtWE'
    'XbXArlpoVy2yqxZb0mvrBks/kKUjyNITZOkKsvQFWTqDLL1Blu6g4/6YmIPm6uL6/sfH9EEqTvm0H0Hu9l1U1+Wqah+W9cvV'
    'y3vnHotsqt+AW5TZQ5arV9Heq9tueox9XS31K1ulcKWpngt5vghC9W7NOmvGv+/gR99vW6V1pkSx0kNQ64NWiqpOnvRVq2my'
    'SPVJ9erWjVCuFlm9nqX6ymWSPzTf5utlkmfP+mKeH8NH0rxK8rtVurUryV+nq3quZdQA5iuiWpQQU2JS4jIlJiUeU2JS4jMl'
    'JiWCKTEpCZgSk5KQKTEpiZgSk5KYKTlI1Th9PeSE89dDTjiBPeSEM9hDTjiFPeSEc9hDTjiJPeSEs9hDTjiNPeSE89iGk8l2'
    'cXbzCEG6SJ6MOyD62MtLtcrIpFb/hHU5vpfX/yrrb4/eNHeZaM+SFwqDFxn1ZtLk5i7OjqOfsHmCgTsyJ4YZNAwz3GGY4Q3D'
    'DH8YZohhmBEMw4xwGGZEwzAjHkj4G0oYH0gcp4EEchpIJKeBhHIaSCyngQRzGkg0p4GEc+pvPJ/sp+vN1P1jKmftX1tzd/XE'
    'Q3PwyOS9LIrl5biqm38CT/OHTG2inBa52j+pzABCWsff748uk+lcNnvfXj9pNl/SzmgyFikk6bO1flmC/qdzycEsnap1EFK7'
    'SxvW9AvZ9PVnysaGnEVSp456HYLYFEgvxjjbc656N9zmu6d3hrqbkn9ssUSdFLv/Dke6iOk6hS6X6TqFLo/pOoUun+k6hS7B'
    'dJ1CV8B0nUJXyHSdQlfEdJ1CV8x0nZSmclp/Gl+c15/GFyf2p/HFmf1pfHFqfxpfnNufxhcn96fxxdn9aXxxen8aX5zfv8DX'
    'pLWev9mXt66+mdvy5CGLPx/RNyjUi4XHo4cyyfLbhgzXuLlAm9N3m42F0rR5ou9y6PdCZMulegxc8SpB3f4bNzMmaAL13wS3'
    '/yZ4/TfB778Jov8mBP03Iey/CVH/TYgHENqGEJ4HEJ9pAAGaBhChaQAhmgYQo2kAQZoGEKVpAGGaehqnJ7vZdTPR/pI9fDEm'
    '2uqQxeNvcgbf7PrbXi8wlhvkaFvNm3/6UVdud0vn6dY9T7feebr1z9OtOE+3wXm6Dc/TbXSebuMzDYdzDbMzjTM600CjM400'
    'OtNQozONNTrTYKMzjTY603Cjf3G8TXbRrgl878rsGeOePmIf9/5JHpvl9tkvNrBvX9krdi8GVmP9cXrfbLTXK/nf0vVKd1Qt'
    '0n/+ypbZZolfv8dXQW8Do64Cc7sKzOsqML+rwERXgQVdBRZ2FVjUVWBxZwW2u9LfWe2nzoo/dVb9qbPyT53Vf+psAKDORgDq'
    'bAigTsWAyXZSIL9eyznBXS0xXP0fmqZ73qe2AAA=')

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

def _legacy_wav_data(encoded, index, enforce_rate=True):
    """Validate the reference PCM16 RIFF writer's exact canonical layout.

    ``enforce_rate=False`` is used only by the read-only inventory so it can
    still report a document whose mapping the native reader would refuse.
    """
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
    if enforce_rate and not (LEGACY_MIN_SAMPLE_RATE <= rate <= LEGACY_MAX_SAMPLE_RATE):
        _legacy_error('loop %d audio sampleRate is outside %d..%d'
                      % (index, LEGACY_MIN_SAMPLE_RATE, LEGACY_MAX_SAMPLE_RATE))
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
    if frames > MAX_PROJECT_FRAMES:
        _legacy_error('loop %d audio exceeds %d frames' % (index, MAX_PROJECT_FRAMES))
    info = {'valid': True, 'sampleRate': rate, 'channels': channels,
            'frames': frames, 'dataBytes': declared}
    return info, data[44:]

def _legacy_wav(encoded, index, enforce_rate=True):
    return _legacy_wav_data(encoded, index, enforce_rate)[0]

def _legacy_load(path_text, command):
    path = Path(path_text).expanduser()
    if not path.is_absolute():
        raise ValueError(command + ' --path must be absolute')
    if path.suffix.lower() != '.alp':
        raise ValueError(command + ' --path must end in .alp')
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
    return path, raw, data

def _legacy_has_data(value):
    """True when a section carries state a native project cannot preserve."""
    if value is None:
        return False
    if isinstance(value, bool):
        return value
    if isinstance(value, (int, float)):
        return value != 0
    if isinstance(value, str):
        return value != ''
    if isinstance(value, (list, tuple)):
        return any(_legacy_has_data(item) for item in value)
    if isinstance(value, dict):
        return any(_legacy_has_data(item) for item in value.values())
    return True

def _legacy_text_field(value, field, limit=4096):
    if not isinstance(value, str):
        _legacy_error('%s is not text' % field)
    if len(value.encode('utf-8')) > limit:
        _legacy_error('%s exceeds %d UTF-8 bytes' % (field, limit))
    return value

def _legacy_number_field(value, field, low, high, integer=False):
    if isinstance(value, bool) or not isinstance(value, (int, float)) \
            or not math.isfinite(value):
        _legacy_error('%s is not a finite number' % field)
    if integer and int(value) != value:
        _legacy_error('%s is not an integer' % field)
    if value < low or value > high:
        _legacy_error('%s is outside %s..%s' % (field, low, high))
    return int(value) if integer else float(value)

def _legacy_bool_field(value, field):
    if type(value) is not bool:
        _legacy_error('%s is not a boolean' % field)
    return value

def _legacy_object_field(value, field, keys):
    if not isinstance(value, dict):
        _legacy_error('%s is not an object' % field)
    extra = sorted(key for key in value if key not in keys)
    if extra:
        _legacy_error('%s has unsupported field %r' % (field, extra[0]))
    return value

def _legacy_default_field(data, key, default):
    if key not in data:
        return
    value = data[key]
    if isinstance(default, bool):
        if type(value) is not bool or value != default:
            _legacy_error('%s is not mapped; only the default %r can be imported'
                          % (key, default))
    elif isinstance(default, (int, float)):
        if isinstance(value, bool) or not isinstance(value, (int, float)) \
                or not math.isfinite(value) or value != default:
            _legacy_error('%s is not mapped; only the default %r can be imported'
                          % (key, default))
    elif value != default:
        _legacy_error('%s is not mapped; only the default %r can be imported'
                      % (key, default))

def _legacy_loop_controls(entry, index, fallback_bpm):
    controls = {
        'volume': _legacy_number_field(entry.get('volume', 1.0),
                                       'loop %d volume' % index, 0, 2),
        'pan': _legacy_number_field(entry.get('pan', 5.0),
                                    'loop %d pan' % index, 0, 10),
        'muted': _legacy_bool_field(entry.get('muted', False),
                                    'loop %d muted' % index),
        'feedback': _legacy_number_field(entry.get('feedback', 0.8),
                                         'loop %d feedback' % index, 0, 1),
        'playbackRate': _legacy_number_field(entry.get('playbackRate', 1.0),
                                             'loop %d playbackRate' % index, 0.25, 2),
        'startDelay': _legacy_number_field(entry.get('startDelay', 0.0),
                                           'loop %d startDelay' % index, 0, 1),
        'dynamicRecorded': _legacy_bool_field(entry.get('dynamicRecorded', False),
                                              'loop %d dynamicRecorded' % index),
    }
    original = entry.get('originalBpm')
    # The reference restore path is `loopData.originalBpm || state.bpm`
    # (resources/ui/Modules/projectManager.js:632). Mirror that fallback so a
    # missing, zero or negative legacy value inherits the project tempo and the
    # imported clip tempo-follows exactly like the legacy restore. Values below
    # -999 stay an intentional bounded refusal: they are not a plausible tempo
    # and must not silently become project metadata.
    if original is None:
        controls['originalBpm'] = fallback_bpm
    else:
        controls['originalBpm'] = _legacy_number_field(
            original, 'loop %d originalBpm' % index, -999, 999, integer=False)
        if controls['originalBpm'] <= 0:
            controls['originalBpm'] = fallback_bpm
    return controls

def _legacy_import_plan(data):
    """Build the exact native mapping for one parsed legacy document.

    Only fields with an exact native equivalent are mapped. Any unsupported,
    unknown, malformed or out-of-range field refuses the whole document before
    the caller writes anything.
    """
    unknown = sorted(key for key in data if key not in LEGACY_TOP_LEVEL_KEYS)
    if unknown:
        _legacy_error('unsupported top-level field %r' % unknown[0])
    for key in LEGACY_UNPORTED_SECTIONS:
        if key in data and _legacy_has_data(data[key]):
            _legacy_error('unsupported section %r is not empty' % key)
    _legacy_default_field(data, 'fxMixTime', '2s')
    _legacy_default_field(data, 'dynamicSnapWindow', 0.1)
    _legacy_default_field(data, 'dynamicStartQuantize', True)
    _legacy_default_field(data, 'inputLatencyMs', 0)
    _legacy_default_field(data, 'autoRecordNext', False)
    _legacy_default_field(data, 'masterVolume', 1.0)
    for key in ('inputParams', 'inputActivePresets', 'effects'):
        if key in data and not isinstance(data[key], dict):
            _legacy_error('%s is not an object' % key)
    if 'inputEffectsState' in data:
        state = data['inputEffectsState']
        if not isinstance(state, dict):
            _legacy_error('inputEffectsState is not an object')
        for key, value in state.items():
            if _legacy_has_data(value):
                _legacy_error('inputEffectsState effect %r is active' % key)

    project_name = _legacy_text_field(data.get('projectName', ''),
                                      'projectName')
    if 'version' in data:
        _legacy_text_field(data['version'], 'version', MAX_LEGACY_NAME)
    sync_enabled = _legacy_bool_field(data.get('syncEnabled', True), 'syncEnabled')
    sync_mode = data.get('syncMode', 'dynamic')
    if sync_mode not in ('off', 'static', 'dynamic'):
        _legacy_error('syncMode %r is not off/static/dynamic' % (sync_mode,))
    bpm = _legacy_number_field(data.get('bpm', 120), 'bpm', 10, 999)
    bars = _legacy_number_field(data.get('bars', 2), 'bars', 1, 64, integer=True)
    time_sig = _legacy_object_field(data.get('timeSig', {'num': 4, 'den': 4}),
                                    'timeSig', ('num', 'den'))
    num = _legacy_number_field(time_sig.get('num'), 'timeSig.num', 1, 32,
                               integer=True)
    den = _legacy_number_field(time_sig.get('den'), 'timeSig.den', 1, 32,
                               integer=True)
    count_in = _legacy_object_field(
        data.get('countIn', {'visual': False, 'audio': False}),
        'countIn', ('visual', 'audio'))
    visual = _legacy_bool_field(count_in.get('visual'), 'countIn.visual')
    audio = _legacy_bool_field(count_in.get('audio'), 'countIn.audio')
    metronome_volume = _legacy_number_field(data.get('metronomeVolume', 0.5),
                                            'metronomeVolume', 0, 2)
    master_mix = _legacy_number_field(data.get('masterMixVolume', 1.0),
                                      'masterMixVolume', 0, 2)
    auto_play = _legacy_bool_field(data.get('autoPlayAfterRecord', True),
                                   'autoPlayAfterRecord')
    if not sync_enabled or sync_mode == 'off':
        mode = 0
    elif sync_mode == 'static':
        mode = 1
    else:
        mode = 2
    parameters = {
        'inputMonitor': False,
        'autoPlayAfterRecord': auto_play,
        'syncMode': mode,
        'syncBpm': bpm,
        'syncBars': bars,
        'syncNum': num,
        'syncDen': den,
        'countInVisual': visual,
        'countInAudio': audio,
        'metronomeEnabled': False,
        'metronomeVolume': metronome_volume,
        'masterGain': master_mix,
    }

    loops_value = data.get('loops', [])
    if not isinstance(loops_value, list):
        _legacy_error('loops is not an array')
    if len(loops_value) > MAX_LEGACY_LOOPS:
        _legacy_error('loops contains %d entries; the native limit is %d'
                      % (len(loops_value), MAX_LEGACY_LOOPS))
    seen_ids = set()
    loops = []
    not_imported = ['version'] if 'version' in data else []
    for key in ('inputParams', 'inputEffectsState', 'inputActivePresets', 'effects'):
        if key in data:
            not_imported.append(key)
    sample_rates = set()
    pool_blocks = 0
    for index, entry in enumerate(loops_value):
        if not isinstance(entry, dict):
            _legacy_error('loop %d is not an object' % index)
        extra = sorted(key for key in entry if key not in LEGACY_LOOP_KEYS)
        if extra:
            _legacy_error('loop %d has unsupported field %r' % (index, extra[0]))
        loop_id = _legacy_number_field(entry.get('id'), 'loop %d id' % index,
                                       0, MAX_LEGACY_LOOPS - 1, integer=True)
        if loop_id in seen_ids:
            _legacy_error('loop %d id %d is duplicated' % (index, loop_id))
        seen_ids.add(loop_id)
        name = _legacy_text_field(entry.get('name', ''), 'loop %d name' % index)
        state = entry.get('state')
        if state not in ('stopped', 'empty'):
            _legacy_error('loop %d state is not stopped/empty' % index)
        chain = entry.get('signalChain', LEGACY_DEFAULT_SIGNAL_CHAIN)
        if chain != LEGACY_DEFAULT_SIGNAL_CHAIN:
            _legacy_error('loop %d signalChain is not the default native order'
                          % index)
        effects = entry.get('effects', {})
        if not isinstance(effects, dict):
            _legacy_error('loop %d effects is not an object' % index)
        for key, value in effects.items():
            if _legacy_has_data(value):
                _legacy_error('loop %d effect %r is enabled' % (index, key))
        presets = entry.get('activePresets', {})
        if not isinstance(presets, dict):
            _legacy_error('loop %d activePresets is not an object' % index)
        if _legacy_has_data(presets):
            _legacy_error('loop %d activePresets is not empty' % index)
        if 'params' in entry:
            if not isinstance(entry['params'], dict):
                _legacy_error('loop %d params is not an object' % index)
            not_imported.append('loop %d params' % index)
        encoded = entry.get('audioWavBase64')
        if encoded is None or encoded == '':
            audio_info, pcm = None, None
        elif isinstance(encoded, str):
            audio_info, pcm = _legacy_wav_data(encoded, index)
            sample_rates.add(audio_info['sampleRate'])
        else:
            _legacy_error('loop %d audio is not a base64 string' % index)
        if audio_info is not None:
            pool_blocks += ((audio_info['frames'] + LEGACY_POOL_BLOCK_FRAMES - 1)
                            // LEGACY_POOL_BLOCK_FRAMES)
        if state == 'stopped' and audio_info is None:
            _legacy_error('loop %d is stopped without audio' % index)
        if state == 'empty' and audio_info is not None:
            _legacy_error('loop %d is empty but has audio' % index)
        duration = entry.get('duration')
        if duration is not None:
            seconds = _legacy_number_field(duration, 'loop %d duration' % index, 0, 1e9)
            expected = (audio_info['frames'] / audio_info['sampleRate']
                        if audio_info else 0.0)
            if abs(seconds - expected) > 1e-3:
                _legacy_error('loop %d duration does not match its audio' % index)
        controls = _legacy_loop_controls(entry, index, bpm)
        loops.append({'id': loop_id, 'name': name, 'state': state,
                      'audio': audio_info, 'pcm': pcm, 'controls': controls})
    if pool_blocks > LEGACY_POOL_MAX_BLOCKS:
        _legacy_error('total audio exceeds %d blocks' % LEGACY_POOL_MAX_BLOCKS)
    if len(sample_rates) > 1:
        _legacy_error('sample-rate mismatch between loops: %s'
                      % ', '.join(str(rate) for rate in sorted(sample_rates)))
    sample_rate = next(iter(sample_rates), LEGACY_DEFAULT_SAMPLE_RATE)
    return {'projectName': project_name, 'parameters': parameters,
            'sampleRate': sample_rate, 'loops': loops,
            'notImported': not_imported}

def _legacy_state_block(parameters):
    try:
        xml = gzip.decompress(base64.b64decode(LEGACY_DEFAULT_STATE_B64)).decode('utf-8')
    except (OSError, ValueError, UnicodeDecodeError):
        raise ValueError('legacy .alp: native state scaffold is unreadable')
    seen = set()

    def replace(match):
        parameter = match.group(1)
        if parameter not in parameters:
            raise ValueError('legacy .alp: native state scaffold contains '
                             'unknown parameter %r' % parameter)
        seen.add(parameter)
        value = parameters[parameter]
        if isinstance(value, bool):
            value = 1 if value else 0
        return '<PARAM id="%s" value="%s"/>' % (parameter, format(value, '.17g'))

    xml = re.sub(r'<PARAM id="([^"]+)" value="[^"]*"/>', replace, xml)
    if seen != set(parameters):
        raise ValueError('legacy .alp: native state scaffold lacks parameters: %s'
                         % ', '.join(sorted(set(parameters) - seen)))
    bindings = ' '.join('binding%d="0"' % index
                        for index in range(179))
    midi = ('<MidiSettings enabled="0" version="13" eqTrack="0" '
            + bindings + '/>')
    xml, count = re.subn(r'<MidiSettings\b[^>]*/>', midi, xml, count=1)
    if count != 1:
        raise ValueError('legacy .alp: native state scaffold lacks MIDI settings')
    if '<AfxRegistry version="2"/>' not in xml:
        raise ValueError('legacy .alp: native state scaffold lacks AFX registry')
    payload = xml.encode('utf-8')
    # JUCE AudioProcessor::copyXmlToBinary: magic, UTF-8 length, XML, trailing NUL.
    return struct.pack('<II', 0x21324356, len(payload)) + payload + b'\0'

def _legacy_float_wav(pcm, channels, sample_rate):
    count = len(pcm) // 2
    samples = array('f', (value[0] / 32768.0
                          for value in struct.iter_unpack('<h', pcm)))
    if sys.byteorder != 'little':
        samples.byteswap()
    data = samples.tobytes()
    frames = count // channels
    block = channels * 4
    return (b'RIFF' + struct.pack('<I', 48 + len(data)) + b'WAVE' +
            b'fmt ' + struct.pack('<I', 16) +
            struct.pack('<HHIIHH', 3, channels, sample_rate,
                        sample_rate * block, block, 32) +
            b'fact' + struct.pack('<I', 4) + struct.pack('<I', frames) +
            b'data' + struct.pack('<I', len(data)) + data)

def _legacy_manifest(plan, state_bytes, audio_hashes):
    tracks = []
    by_id = {record['id']: record for record in plan['loops']}
    for track_id in range(MAX_LEGACY_LOOPS):
        record = by_id.get(track_id)
        if record is None:
            tracks.append({
                'id': track_id, 'name': '', 'sourceChannels': 2, 'length': 0,
                'volume': 1.0, 'pan': 5.0, 'muted': False,
                'feedback': 0.8, 'playbackRate': 1.0, 'startDelay': 0.0,
                'reverse': False, 'dynamicRecorded': False})
            continue
        controls = record['controls']
        audio = record['audio']
        track = {
            'id': track_id, 'name': record['name'],
            'sourceChannels': audio['channels'] if audio else 2,
            'length': audio['frames'] if audio else 0,
            'volume': controls['volume'], 'pan': controls['pan'],
            'muted': controls['muted'], 'feedback': controls['feedback'],
            'playbackRate': controls['playbackRate'],
            'startDelay': controls['startDelay'], 'reverse': False,
            'dynamicRecorded': controls['dynamicRecorded'],
            'originalBpm': controls['originalBpm']}
        if audio:
            path = 'audio/loop-%02d.wav' % track_id
            track['audio'] = path
            track['audioSha256'] = audio_hashes[track_id]
        tracks.append(track)
    manifest = {
        'format': 'aion-project', 'formatVersion': 1,
        'appVersion': 'legacy-alp-import',
        'createdUtc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
        'projectName': plan['projectName'],
        'sampleRate': plan['sampleRate'], 'snapshotFrame': 0,
        'state': 'state.bin',
        'stateSha256': hashlib.sha256(state_bytes).hexdigest(),
        'tracks': tracks,
    }
    return json.dumps(manifest, ensure_ascii=False, allow_nan=False,
                      separators=(',', ':')).encode('utf-8')

def _legacy_publish(temporary, destination, overwrite):
    if overwrite:
        os.replace(temporary, destination)
        return
    try:
        os.link(temporary, destination)
    except FileExistsError:
        raise ValueError('project import-legacy destination exists; pass --overwrite')
    except OSError:
        if destination.exists():
            raise ValueError('project import-legacy destination exists; pass --overwrite')
        os.replace(temporary, destination)
    else:
        temporary.unlink(missing_ok=True)

def legacy_import(path_text, output_text, overwrite=False):
    """Map one legacy `.alp` into a version-1 `.aionp` archive.

    The conversion is local and bounded. It never opens a project, touches a
    running session or changes the recent/recovery pointers; the resulting
    archive is then handled by the existing native `project open` transaction.
    """
    _path, _raw, data = _legacy_load(path_text, 'project import-legacy')
    destination = Path(output_text).expanduser()
    if not destination.is_absolute():
        raise ValueError('project import-legacy --output must be absolute')
    if destination.suffix.lower() != '.aionp':
        raise ValueError('project import-legacy --output must end in .aionp')
    plan = _legacy_import_plan(data)
    state_bytes = _legacy_state_block(plan['parameters'])
    if len(state_bytes) > MAX_PROJECT_STATE:
        raise ValueError('legacy .alp: mapped native state exceeds %d bytes'
                         % MAX_PROJECT_STATE)
    destination.parent.mkdir(parents=True, exist_ok=True)
    handle = tempfile.NamedTemporaryFile(
        prefix='.aionp-import-', suffix='.tmp', dir=str(destination.parent),
        delete=False)
    temporary = Path(handle.name)
    handle.close()
    audio_hashes = {}
    try:
        with zipfile.ZipFile(temporary, 'w', zipfile.ZIP_STORED) as archive:
            archive.writestr('state.bin', state_bytes)
            for record in plan['loops']:
                if record['audio'] is None:
                    continue
                path = 'audio/loop-%02d.wav' % record['id']
                wav = _legacy_float_wav(record['pcm'],
                                        record['audio']['channels'],
                                        record['audio']['sampleRate'])
                archive.writestr(path, wav)
                audio_hashes[record['id']] = hashlib.sha256(wav).hexdigest()
            archive.writestr('manifest.json',
                             _legacy_manifest(plan, state_bytes, audio_hashes))
        _legacy_publish(temporary, destination, overwrite)
    except Exception:
        temporary.unlink(missing_ok=True)
        raise
    return {
        'ok': True, 'command': 'project import-legacy',
        'format': 'aion-project', 'formatVersion': 1,
        'sourcePath': str(_path), 'path': str(destination),
        'projectName': plan['projectName'], 'sampleRate': plan['sampleRate'],
        'loops': [{'id': record['id'], 'name': record['name'],
                   'hasAudio': record['audio'] is not None}
                  for record in plan['loops']],
        'notImported': plan['notImported'],
        'bytes': destination.stat().st_size,
    }

def inspect_legacy(path_text):
    """Read-only inventory of one legacy `.alp` JSON project."""
    path, raw, data = _legacy_load(path_text, 'project inspect-legacy')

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
            has_audio, audio = True, _legacy_wav(encoded, index,
                                                  enforce_rate=False)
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
    try:
        plan = _legacy_import_plan(data)
        mapping = {
            'importable': True,
            'projectName': plan['projectName'],
            'parameters': plan['parameters'],
            'sources': {
                'projectName': 'projectName', 'masterGain': 'masterMixVolume',
                'syncBpm': 'bpm', 'syncBars': 'bars',
                'syncNum': 'timeSig.num', 'syncDen': 'timeSig.den',
                'syncMode': 'syncEnabled + syncMode',
                'countInVisual': 'countIn.visual',
                'countInAudio': 'countIn.audio',
                'metronomeVolume': 'metronomeVolume',
                'autoPlayAfterRecord': 'autoPlayAfterRecord',
            },
            'sampleRate': plan['sampleRate'],
            'loops': [{'id': record['id'], 'name': record['name'],
                       'state': record['state'],
                       'sourceChannels': (record['audio']['channels']
                                          if record['audio'] else 2),
                       'length': (record['audio']['frames']
                                  if record['audio'] else 0),
                       'duration': (record['audio']['frames']
                                    / record['audio']['sampleRate']
                                    if record['audio'] else 0.0),
                       'audio': record['audio'],
                       'controls': record['controls']}
                      for record in plan['loops']],
            'notImported': plan['notImported'],
        }
    except ValueError as error:
        mapping = {'importable': False, 'refusal': str(error)[:240]}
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
        'mapping': mapping,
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

PLUGIN_SCAN_POLL_SECONDS = 0.05
PLUGIN_FOLDER_ACTIONS = {
    'get-paths': 'getPaths',
    'add-path': 'addPath',
    'remove-path': 'removePath',
    'scan-folders': 'scanFolders',
    'cancel-scan': 'cancelScan',
    'scan-state': 'scanState',
    'scan-result': 'scanResult',
}
PLUGIN_ACTION_ALIASES = {
    'paths': 'get-paths', 'folders': 'get-paths', 'getPaths': 'get-paths',
    'add-folder': 'add-path', 'addPath': 'add-path',
    'remove-folder': 'remove-path', 'removePath': 'remove-path',
    'scanFolders': 'scan-folders',
    'cancelScan': 'cancel-scan',
    'scanState': 'scan-state',
    'scanResult': 'scan-result',
}

def plugin_scan_number(value):
    return value if type(value) is int else 0

def plugin_scan_state_from(reply):
    if not isinstance(reply, dict):
        return {}
    state = reply.get('scanState')
    if not isinstance(state, dict):
        state = reply.get('pluginScan')
    return state if isinstance(state, dict) else {}

def classify_plugin_scan(scan_state, status=None, error=None):
    state = scan_state if isinstance(scan_state, dict) else {}
    text = str((status if status is not None else state.get('status', '')) or '')
    error_text = str((error if error is not None else state.get('error', '')) or '')
    if bool(state.get('active')):
        return 'active'
    serial = plugin_scan_number(state.get('serial'))
    completed = plugin_scan_number(state.get('completedSerial'))
    if serial > completed:
        return 'failed-start'
    if serial and completed and serial < completed:
        return 'stale-generation'
    lowered = text.strip().lower()
    # Native terminal statuses are authoritative. Successful completed scans
    # append discovery warnings that may include a folder path containing
    # "cancel", and failed scans may mention cancellation in their detail.
    if lowered.startswith('scan cancelled'):
        return 'cancelled'
    if lowered.startswith('scan failed') or lowered.startswith('failed'):
        return 'failed'
    if lowered.startswith('scan complete'):
        return 'completed'
    if 'cancel' in lowered:
        return 'cancelled'
    if 'fail' in lowered:
        return 'failed'
    if error_text and lowered not in ('', 'idle'):
        return 'failed'
    if serial == 0 and completed == 0:
        return 'idle'
    if lowered in ('', 'idle'):
        return 'idle'
    return 'unknown'

def plugin_scan_reply_state(reply):
    status = reply.get('status') if isinstance(reply, dict) and 'status' in reply else None
    error = reply.get('error') if isinstance(reply, dict) and 'error' in reply else None
    return classify_plugin_scan(plugin_scan_state_from(reply), status=status, error=error)

def plugin_scan_result_reply(reply):
    scan_state = plugin_scan_state_from(reply)
    state = plugin_scan_reply_state(reply)
    result = dict(reply, state=state)
    if state == 'completed':
        return result
    result['ok'] = False
    message = (reply.get('error') or scan_state.get('error')
               or reply.get('status') or scan_state.get('status'))
    if state == 'cancelled':
        message = message or 'Plugin scan cancelled'
    elif state == 'failed-start':
        message = message or 'Plugin scan failed to start'
    elif state == 'failed':
        message = message or 'Plugin scan failed'
        result['state'] = 'failed'
    elif state == 'active':
        result['state'] = 'failed'
        message = message or 'Plugin scan did not complete'
    else:
        message = message or 'Plugin scan did not complete'
        if state in ('idle', 'unknown'):
            result['state'] = 'failed'
    result['error'] = str(message)
    return result

def plugin_scan_is_async(args):
    return (bool(getattr(args, 'no_wait', False))
            or getattr(args, 'timeout', None) is not None)

def plugin_scan_start_failure(reply):
    error_text = str(reply.get('error', '') or '')
    lowered = error_text.lower()
    if 'already running' in lowered:
        return dict(reply, state='active')
    if 'could not start' in lowered or lowered.startswith('scan failed'):
        return dict(reply, state='failed-start')
    return dict(reply, state='failed')

def plugin_scan_start_result(endpoint, reply):
    result = plugin_scan_start_failure(reply if isinstance(reply, dict) else {'ok': False})
    if result.get('state') == 'active' and not isinstance(result.get('scanState'), dict):
        observed = invoke(endpoint, {'operation': 'pluginLibrary', 'action': 'scanState'})
        if observed.get('ok'):
            result['scanState'] = observed.get('scanState')
            if isinstance(observed.get('folders'), list):
                result['folders'] = observed['folders']
            if isinstance(observed.get('scanState'), dict):
                result['state'] = classify_plugin_scan(observed['scanState'])
    return result

def wait_plugin_scan(endpoint, args, request, reply, label='scan'):
    started_state = plugin_scan_state_from(reply)
    started_serial = plugin_scan_number(started_state.get('serial'))
    started_generation = request.get('generation')
    if started_serial <= 0:
        return {'ok': False, 'state': 'failed-start',
                'error': 'Plugin scan did not report an active scan serial',
                'scanState': started_state}
    deadline = time.monotonic() + max(0.0, float(args.timeout))
    while True:
        observed = invoke(endpoint, {'operation': 'snapshot'})
        if not observed.get('ok'):
            return dict(observed, state='failed', scanState=started_state,
                        startedGeneration=started_generation)
        current_generation = observed.get('generation')
        observed_scan = observed.get('pluginScan')
        if not isinstance(observed_scan, dict):
            return {'ok': False, 'state': 'failed',
                    'error': 'Plugin scan state unavailable',
                    'generation': current_generation,
                    'scanState': started_state}
        if started_generation is not None and current_generation != started_generation:
            result = {'ok': False, 'state': 'stale-generation',
                      'error': 'Audio generation changed before the plugin ' + label + ' completed; '
                               'inspect with plugins scan-state or plugins scan-result',
                      'generation': current_generation,
                      'startedGeneration': started_generation,
                      'scanState': observed_scan}
            if isinstance(observed.get('pluginScanFolders'), list):
                result['folders'] = observed['pluginScanFolders']
            return result
        serial = plugin_scan_number(observed_scan.get('serial'))
        completed = plugin_scan_number(observed_scan.get('completedSerial'))
        active = bool(observed_scan.get('active'))
        if serial != started_serial:
            result = {'ok': False, 'state': 'stale-generation',
                      'error': 'Plugin scan state changed before this scan completed; '
                               'inspect with plugins scan-state or plugins scan-result',
                      'generation': current_generation,
                      'startedGeneration': started_generation,
                      'startedSerial': started_serial,
                      'scanState': observed_scan}
            if isinstance(observed.get('pluginScanFolders'), list):
                result['folders'] = observed['pluginScanFolders']
            return result
        if not active:
            if completed == started_serial:
                result_reply = invoke(endpoint, {'operation': 'pluginLibrary', 'action': 'scanResult'})
                if not result_reply.get('ok'):
                    return dict(result_reply, state='failed')
                result_state = plugin_scan_state_from(result_reply)
                if (plugin_scan_number(result_state.get('serial')) != started_serial
                        or bool(result_state.get('active'))
                        or plugin_scan_number(result_state.get('completedSerial')) < started_serial):
                    return {'ok': False, 'state': 'stale-generation',
                            'error': 'Plugin scan result no longer matches this scan; '
                                     'inspect with plugins scan-state or plugins scan-result',
                            'generation': current_generation,
                            'startedGeneration': started_generation,
                            'startedSerial': started_serial,
                            'scanState': result_state or observed_scan}
                return plugin_scan_result_reply(result_reply)
            if completed < started_serial:
                status_text = str(observed_scan.get('status', '') or '')
                error_text = (str(observed_scan.get('error', '') or '')
                              or status_text or 'Plugin scan did not complete after starting')
                return {'ok': False, 'state': 'failed-start', 'error': error_text,
                        'status': status_text,
                        'generation': current_generation,
                        'startedGeneration': started_generation,
                        'startedSerial': started_serial,
                        'scanState': observed_scan}
            return {'ok': False, 'state': 'stale-generation',
                    'error': 'Plugin scan completion serial does not match this scan; '
                             'inspect with plugins scan-state or plugins scan-result',
                    'generation': current_generation,
                    'startedGeneration': started_generation,
                    'startedSerial': started_serial,
                    'scanState': observed_scan}
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return {'ok': False, 'state': 'active',
                    'error': 'Plugin ' + label + ' is still active; '
                             'inspect with plugins scan-state or plugins scan-result',
                    'generation': current_generation,
                    'startedGeneration': started_generation,
                    'startedSerial': started_serial,
                    'scanState': observed_scan}
        time.sleep(min(PLUGIN_SCAN_POLL_SECONDS, remaining))

def wait_plugin_scan_folders(endpoint, args, request, reply):
    return wait_plugin_scan(endpoint, args, request, reply, label='folder scan')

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
    chain_preset = commands.add_parser('chainpreset', help='Shared order-only chain preset library for loops and InputId 0')
    chain_preset_commands = chain_preset.add_subparsers(dest='chain_preset_action', required=True)
    chain_preset_commands.add_parser('list', help='List user chain presets')
    chain_preset_save = chain_preset_commands.add_parser('save', help='Save a current chain order under a new name')
    chain_preset_save.add_argument('--name', required=True)
    chain_preset_save.add_argument('--track', type=track, help='Save this loop chain instead of InputId 0')
    chain_preset_save.add_argument('--sampler', type=int, help='Save this sampler chain instead of InputId 0')
    chain_preset_apply = chain_preset_commands.add_parser('apply', help='Recall a chain preset order only')
    chain_preset_apply.add_argument('--preset-id', type=int, required=True)
    chain_preset_apply.add_argument('--track', type=track, help='Apply to this loop instead of InputId 0')
    chain_preset_apply.add_argument('--sampler', type=int, help='Apply to this sampler instead of InputId 0')
    chain_preset_rename = chain_preset_commands.add_parser('rename', help='Rename a chain preset')
    chain_preset_rename.add_argument('--preset-id', type=int, required=True)
    chain_preset_rename.add_argument('--name', required=True)
    chain_preset_duplicate = chain_preset_commands.add_parser('duplicate', help='Duplicate a chain preset under a new name')
    chain_preset_duplicate.add_argument('--preset-id', type=int, required=True)
    chain_preset_duplicate.add_argument('--name', required=True)
    chain_preset_move = chain_preset_commands.add_parser('move', help='Move a chain preset one position')
    chain_preset_move.add_argument('--preset-id', type=int, required=True)
    chain_preset_move.add_argument('--direction', choices=('up', 'down'), required=True)
    chain_preset_delete = chain_preset_commands.add_parser('delete', help='Delete a chain preset')
    chain_preset_delete.add_argument('--preset-id', type=int, required=True)
    full_preset = commands.add_parser('fullpreset', help='Factory loop FULL PRESET: list, get the current target state, or apply an available entry')
    full_preset.add_argument('track', type=track)
    full_preset.add_argument('action', choices=('list', 'apply', 'get'))
    full_preset.add_argument('--name', help='Factory full preset name, e.g. "Voice (Lead)"')
    drone = commands.add_parser('drone', help='Native drone session: factory synth presets, parameters and get')
    drone_commands = drone.add_subparsers(dest='drone_action', required=True)
    drone_get = drone_commands.add_parser('get', help='Report native drones, factory preset catalog and parameter revisions')
    drone_get.add_argument('id', nargs='?', type=int)
    drone_commands.add_parser('presets', help='List the factory drone synth preset catalog')
    drone_solo = drone_commands.add_parser('solo', help='Toggle exclusive solo for one native drone')
    drone_solo.add_argument('id', type=int)
    drone_solo.add_argument('state', nargs='?', choices=('on', 'off'))
    drone_export = drone_commands.add_parser('export', help='Export a native drone wet WAV plus its dry sibling through the native chooser')
    drone_export.add_argument('id', type=int)
    drone_export.add_argument('filename', help='Suggested destination filename (.wav); dry is written beside it as <stem>.dry.wav')
    drone_preset = drone_commands.add_parser('preset', help='Recall one factory drone synth preset atomically')
    drone_preset.add_argument('id', type=int)
    drone_preset.add_argument('name')
    drone_param = drone_commands.add_parser('param', help='Set one native drone parameter (including dedicated percussion, natural and evolving-texture model controls)')
    drone_param.add_argument('id', type=int)
    drone_param.add_argument('key')
    drone_param.add_argument('value', help='JSON number/boolean/string, or a plain string such as kick/snare/metallic/texture/natural')
    drone_commands.add_parser('user-presets', help='List saved user drone synth presets with stable IDs')
    drone_user_save = drone_commands.add_parser('user-preset-save', help='Save the current drone synth parameters as a named user preset')
    drone_user_save.add_argument('id', type=int)
    drone_user_save.add_argument('name')
    drone_user_apply = drone_commands.add_parser('user-preset-apply', help='Apply a saved user drone synth preset to a drone')
    drone_user_apply.add_argument('id', type=int)
    drone_user_apply.add_argument('preset_id', type=int)
    drone_user_delete = drone_commands.add_parser('user-preset-delete', help='Delete a saved user drone synth preset')
    drone_user_delete.add_argument('preset_id', type=int)
    drone_user_rename = drone_commands.add_parser('user-preset-rename', help='Rename a saved user drone synth preset while keeping its IDs and sound')
    drone_user_rename.add_argument('preset_id', type=int)
    drone_user_rename.add_argument('name')
    drone_freeze = drone_commands.add_parser('freeze', help='Spectral freeze on DroneId 0: bounded loop/sampler capture start, stop, clear or status')
    freeze_commands = drone_freeze.add_subparsers(dest='freeze_action', required=True)
    freeze_start = freeze_commands.add_parser('start', help='Capture an immutable loop or sampler region and sustain it through DroneId 0')
    freeze_start.add_argument('id', type=int)
    freeze_start.add_argument('--source', choices=('loop', 'sampler'), required=True)
    freeze_start.add_argument('--source-track', type=int, required=True)
    freeze_start.add_argument('--region-start', type=int, default=0)
    freeze_start.add_argument('--original-pitch', action='store_true', default=None)
    freeze_start.add_argument('--scale', type=int, default=None)
    freeze_start.add_argument('--midi-note', type=float, default=None)
    freeze_start.add_argument('--morph-ms', type=int, default=0)
    for freeze_name, freeze_help in (('stop', 'Stop spectral freeze playback but keep its selection'),
                                     ('clear', 'Stop and clear spectral freeze selection and capture'),
                                     ('status', 'Report spectral freeze model and audio status')):
        freeze_entry = freeze_commands.add_parser(freeze_name, help=freeze_help)
        if freeze_name != 'status':
            freeze_entry.add_argument('id', type=int)
        else:
            freeze_entry.add_argument('id', nargs='?', type=int, default=0)
    input_audio = commands.add_parser('input', help='InputId 0 strip, input FX chain and input FX preset library')
    input_commands = input_audio.add_subparsers(dest='input_action', required=True)
    def input_parser(name, help_text, input_id=True):
        entry = input_commands.add_parser(name, help=help_text)
        if input_id:
            entry.add_argument('--input-id', type=int, default=0,
                               help='Native input ID; only 0 exists')
        return entry
    input_parser('get', 'Read the InputId 0 strip and FX preset metadata', input_id=False)
    input_set = input_parser('set', 'Set InputId 0 strip fields')
    input_set.add_argument('--source', choices=('stereo', 'mono-left', 'mono-right', 'hosted-instrument'))
    input_set.add_argument('--trim', type=float)
    input_set.add_argument('--fader', type=float)
    input_set.add_argument('--pan', type=float)
    input_set.add_argument('--mute', choices=('on', 'off'))
    input_set.add_argument('--solo', choices=('on', 'off'))
    input_set.add_argument('--capture', choices=('dry', 'wet'))
    input_monitor = input_parser('monitor', 'Set the InputId 0 monitor level (0..2)', input_id=False)
    input_monitor.add_argument('level', type=float)
    input_chain = input_parser('chain', 'Set the InputId 0 FX chain order atomically')
    input_chain.add_argument('order')
    input_fx = input_parser('fx', 'Edit one InputId 0 FX placement')
    input_fx.add_argument('--slot', type=int, required=True)
    input_fx.add_argument('--backend')
    input_fx.add_argument('--enabled', choices=('on', 'off'))
    input_fx.add_argument('--parameters', type=strict_json)
    input_fx.add_argument('--preset')
    input_fx.add_argument('--reset', action='store_true')
    input_fx.add_argument('--expected-backend')
    input_fx.add_argument('--width-band', type=int)
    input_fx.add_argument('--width-edge', type=float)
    input_parser('presets', 'List the InputId 0 FX-only preset library', input_id=False)
    input_save = input_parser('save-preset', 'Save the current InputId 0 FX chain as a named preset')
    input_save.add_argument('--name', required=True)
    input_apply = input_parser('apply-preset', 'Apply a saved InputId 0 FX preset (complete FX state)')
    input_apply.add_argument('--preset-id', type=int, required=True)
    input_apply_chain = input_parser('apply-chain-preset', 'Recall only a saved InputId 0 preset chain order')
    input_apply_chain.add_argument('--preset-id', type=int, required=True)
    input_rename = input_parser('rename-preset', 'Rename a saved InputId 0 FX preset')
    input_rename.add_argument('--preset-id', type=int, required=True)
    input_rename.add_argument('--name', required=True)
    input_duplicate = input_parser('duplicate-preset', 'Duplicate a saved InputId 0 FX preset under a new name')
    input_duplicate.add_argument('--preset-id', type=int, required=True)
    input_duplicate.add_argument('--name', required=True)
    input_move = input_parser('move-preset', 'Move a saved InputId 0 FX preset one position')
    input_move.add_argument('--preset-id', type=int, required=True)
    input_move.add_argument('--direction', choices=('up', 'down'), required=True)
    input_delete = input_parser('delete-preset', 'Delete a saved InputId 0 FX preset')
    input_delete.add_argument('--preset-id', type=int, required=True)
    hosted = commands.add_parser('hosted', help='InputId 0 native VST3/LV2 hosted instrument owner')
    hosted_commands = hosted.add_subparsers(dest='hosted_action', required=True)
    hosted_commands.add_parser('formats', help='List supported hosted plugin formats')
    hosted_discover = hosted_commands.add_parser('discover', help='Discover installed VST3/LV2 plugin identities')
    hosted_discover.add_argument('--path', action='append', dest='paths',
                                 help='Optional explicit plugin file or directory (repeatable, max 8)')
    hosted_commands.add_parser('get', help='Read hosted instrument identity, availability and state')
    hosted_load = hosted_commands.add_parser('load', help='Load a plugin by stable identity and route it as InputId 0')
    hosted_load.add_argument('--format', choices=('VST3', 'LV2'), required=True)
    hosted_load.add_argument('--identifier', required=True)
    hosted_load.add_argument('--unique-id', type=int, required=True)
    hosted_load.add_argument('--state', help='Optional opaque plugin state (base64)')
    hosted_state = hosted_commands.add_parser('set-state', help='Apply opaque plugin state atomically to the loaded plugin')
    hosted_state.add_argument('--state', required=True)
    hosted_commands.add_parser('unload', help='Unload the hosted instrument and return InputId 0 to hardware input')
    hosted_effect = commands.add_parser('hosted-effect', help='InputId 0 hosted VST3/LV2 effect insert owner')
    hosted_effect_commands = hosted_effect.add_subparsers(dest='hosted_effect_action', required=True)
    hosted_effect_get = hosted_effect_commands.add_parser('get', help='Read hosted effect identity, state, bypass, status and latency')
    hosted_effect_get.add_argument('--placement-id', type=int, help='Durable hosted placement ID')
    hosted_effect_bypass = hosted_effect_commands.add_parser('bypass', help='Set the hosted effect bypass flag')
    hosted_effect_bypass.add_argument('--off', dest='bypass', action='store_false', default=True,
                                      help='Unbypass the hosted effect')
    hosted_effect_bypass.add_argument('--placement-id', type=int, help='Durable hosted placement ID')
    hosted_effect_unload = hosted_effect_commands.add_parser('unload', help='Unload the hosted effect insert from InputId 0')
    hosted_effect_unload.add_argument('--placement-id', type=int, help='Durable hosted placement ID')
    hosted_effect_state = hosted_effect_commands.add_parser('set-state', help='Apply opaque plugin state to the hosted effect')
    hosted_effect_state.add_argument('--state', required=True)
    hosted_effect_state.add_argument('--placement-id', type=int, help='Durable hosted placement ID')
    plugins = commands.add_parser('plugins', help='Verified VST3/LV2 plugin library (instruments and effects)')
    plugins_commands = plugins.add_subparsers(dest='plugins_action', required=True)
    plugins_commands.add_parser('list', help='List library entries with reference, name, format, type and status')
    plugins_scan = plugins_commands.add_parser('scan', help='Scan installed plugins and refresh library status '
                                                     '(synchronous by default; --no-wait/--timeout start the native async scan)')
    plugins_scan.add_argument('--path', action='append', dest='paths',
                              help='Optional explicit plugin file or directory (repeatable, max 8)')
    plugins_scan.add_argument('--no-wait', action='store_true',
                              help='Start an asynchronous native scan and return the active scan state immediately')
    plugins_scan.add_argument('--timeout', type=float, default=None,
                              help='Wait up to SECONDS for an asynchronous native scan (implies async; 0 polls once)')
    plugins_add = plugins_commands.add_parser('add', help='Add a scanned/verified plugin under a library reference')
    plugins_add.add_argument('--reference', required=True)
    plugins_add.add_argument('--format', choices=('VST3', 'LV2'), required=True)
    plugins_add.add_argument('--identifier', required=True)
    plugins_add.add_argument('--unique-id', type=int, required=True)
    plugins_remove = plugins_commands.add_parser('remove', help='Remove one library entry by stable key')
    plugins_remove.add_argument('--key', type=int, required=True)
    plugins_rename = plugins_commands.add_parser('rename', help='Rename one library reference preserving its key/identity')
    plugins_rename.add_argument('--key', type=int, required=True)
    plugins_rename.add_argument('--reference', required=True)
    plugins_open = plugins_commands.add_parser('open', help='Open a verified library instrument as InputId 0 source or effect as InputId 0 WET insert')
    plugins_open.add_argument('--key', type=int, required=True)
    plugins_bypass = plugins_commands.add_parser('bypass', help='Bypass or enable a loaded library effect insert')
    plugins_bypass.add_argument('--key', type=int, required=True)
    plugins_bypass.add_argument('--off', dest='bypass', action='store_false', default=True,
                                help='Unbypass the loaded effect insert')
    plugins_bypass.add_argument('--placement-id', type=int, help='Optional durable hosted placement ID')
    plugins_unload = plugins_commands.add_parser('unload', help='Unload a loaded library effect insert from InputId 0')
    plugins_unload.add_argument('--key', type=int, required=True)
    plugins_unload.add_argument('--placement-id', type=int, help='Optional durable hosted placement ID')
    plugins_commands.add_parser('get-paths', aliases=('paths', 'folders', 'getPaths'),
                                help='List persistent Config plugin scan folders and current scan state')
    plugins_add_path = plugins_commands.add_parser('add-path', aliases=('add-folder', 'addPath'),
                                                   help='Add a persistent Config plugin scan folder')
    plugins_add_path.add_argument('path', help='Existing plugin folder path')
    plugins_remove_path = plugins_commands.add_parser('remove-path', aliases=('remove-folder', 'removePath'),
                                                      help='Remove a persistent Config plugin scan folder')
    plugins_remove_path.add_argument('path', help='Configured plugin folder path')
    plugins_scan_folders = plugins_commands.add_parser('scan-folders', aliases=('scanFolders',),
                                                       help='Start an asynchronous scan of persistent Config plugin folders '
                                                            '(native default VST3/LV2 locations when none are configured)')
    plugins_scan_folders.add_argument('--no-wait', action='store_true',
                                      help='Return the active scan state immediately after starting')
    plugins_scan_folders.add_argument('--timeout', type=float, default=120.0,
                                      help='Seconds to wait for completion (default 120, 0 polls once)')
    plugins_commands.add_parser('cancel-scan', aliases=('cancelScan',),
                                help='Request cancellation of the active plugin scan')
    plugins_commands.add_parser('scan-state', aliases=('scanState',),
                                help='Report the current plugin scan state')
    plugins_commands.add_parser('scan-result', aliases=('scanResult',),
                                help='Report the current plugin scan results and state')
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
    reaper = commands.add_parser('reaper',
        help='Export committed stopped loops or the completed RECORD MASTER take and its stems as a REAPER .rpp plus relative WAV media')
    reaper_commands = reaper.add_subparsers(dest='reaper_action', required=True)
    reaper_export = reaper_commands.add_parser('export', help='Write one .rpp and one media WAV')
    reaper_export.add_argument('track', type=track)
    reaper_export.add_argument('--output', required=True,
        help='Absolute existing directory, or an explicit absolute .rpp path')
    reaper_export_performance = reaper_commands.add_parser('export-performance',
        help='Write one .rpp with every committed stopped loop and its own media WAV')
    reaper_export_performance.add_argument('--output', required=True,
        help='Absolute existing directory, or an explicit absolute .rpp path')
    reaper_export_master = reaper_commands.add_parser('export-master',
        help='Write one .rpp plus aligned float32 stereo WAV media for the completed RECORD MASTER take and its EXP INPUT/ALL stems')
    reaper_export_master.add_argument('--output', required=True,
        help='Absolute existing directory, or an explicit absolute .rpp path')
    reaper_export_master.add_argument('--overwrite', action='store_true',
        help='Allow transactional replacement of an existing project and its derived media files')
    master = commands.add_parser('master', help='Explicit performed-master and input 0/loop/drone/sampler DRY/WET stem recording (unmastered float32 WAVs)')
    master_commands = master.add_subparsers(dest='master_action', required=True)
    master_record = master_commands.add_parser('record', help='Start recording the performed input+loop+drone+sampler mix plus input 0, loop, drone and sampler DRY/WET stems')
    master_record.add_argument('--output', required=True,
        help='Absolute .wav destination for the unmastered master take')
    master_record.add_argument('--overwrite', action='store_true',
        help='Allow replacing an existing destination')
    master_commands.add_parser('stop', help='Stop and finalize the current master take')
    master_save = master_commands.add_parser('save',
        help='Save the completed local master take to a chosen .wav destination plus its aligned stems')
    master_save.add_argument('--output', required=True,
        help='Absolute .wav destination for the saved unmastered master take')
    master_save.add_argument('--overwrite', action='store_true',
        help='Allow replacing an existing destination and its derived stems')
    master_commands.add_parser('status', help='Report the current master-recording state')
    sampler = commands.add_parser('sampler',
        help='Native sampler tracks: load/play/stop, destructive reverse/normalize, mixer controls, isolated regular FX chain and presets')
    sampler_commands = sampler.add_subparsers(dest='sampler_action', required=True)
    sampler_get = sampler_commands.add_parser('get', help='Report every sampler track')
    sampler_get.add_argument('id', nargs='?', type=int)
    sampler_load = sampler_commands.add_parser('load', help='Load a RIFF/WAVE file into one sampler')
    sampler_load.add_argument('id', type=int)
    sampler_load.add_argument('path')
    for sampler_name, sampler_help in (
            ('play', 'Start a loaded sampler'),
            ('stop', 'Stop a sampler, keeping its clip'),
            ('toggle', 'Toggle play/stop'),
            ('solo', 'Toggle exclusive solo for one sampler'),
            ('reverse', 'Reverse the loaded clip through the sampler audio owner'),
            ('normalize', 'Peak-normalize the loaded clip to 0 dB'),
            ('clear', 'Release the loaded clip and stop the sampler')):
        sampler_entry = sampler_commands.add_parser(sampler_name, help=sampler_help)
        sampler_entry.add_argument('id', type=int)
    for sampler_name in ('mute', 'loop'):
        sampler_entry = sampler_commands.add_parser(sampler_name)
        sampler_entry.add_argument('id', type=int)
        sampler_entry.add_argument('value', nargs='?', choices=('on', 'off'))
    for sampler_name, sampler_help in (
            ('speed', 'Playback speed 0.1..4.0'),
            ('volume', 'Gain 0..2'),
            ('pan', 'Pan 0..10 (5 centre)'),
            ('name', 'Track name (max 48 bytes)')):
        sampler_entry = sampler_commands.add_parser(sampler_name, help=sampler_help)
        sampler_entry.add_argument('id', type=int)
        sampler_entry.add_argument('value')
    sampler_commands.add_parser('stopall', help='Stop every sampler')
    sampler_chain = sampler_commands.add_parser('chain',
        help='Read or edit the isolated regular FX chain on one sampler')
    sampler_chain.add_argument('id', type=int)
    sampler_chain.add_argument('action',
        choices=('get', 'set', 'preset', 'preset-id', 'reset', 'full'))
    sampler_chain.add_argument('value', nargs='?')
    sampler_fx = sampler_commands.add_parser('fx',
        help='Edit one sampler regular effect (including non-destructive chain Reverse)')
    sampler_fx.add_argument('id', type=int)
    sampler_fx.add_argument('effect',
        choices=('reverse', 'equalizer', 'compressor', 'distortion', 'overdrive',
                 'fuzz', 'delay', 'reverb', 'dusk', 'zigZ', 'griz'))
    sampler_fx.add_argument('--on', dest='enabled', action='store_const', const=True, default=None,
        help='Enable the target effect (boolean flag, takes no value)')
    sampler_fx.add_argument('--off', dest='enabled', action='store_const', const=False,
        help='Disable the target effect')
    sampler_fx.add_argument('--preset')
    sampler_fx.add_argument('--values', help='JSON array of effect values in native order')
    sampler_fx.add_argument('--repeat-mode', choices=('feedback', 'exact'))
    sampler_fx.add_argument('--repeat-count', type=int)
    sampler_fx.add_argument('--reset', action='store_true')
    sampler_fx.add_argument('--engine', choices=('convolution',))
    tracker = commands.add_parser('tracker', help='Native loop-target tracker song, editing and transport')
    tracker_commands = tracker.add_subparsers(dest='tracker_action', required=True)
    tracker_commands.add_parser('status', help='Report playback row/pattern and song revision')
    tracker_commands.add_parser('get', help='Read the complete tracker song')
    tracker_play = tracker_commands.add_parser('play', help='Start pattern or playlist playback on the native sample clock')
    tracker_play.add_argument('--mode', choices=('song', 'pattern'))
    tracker_play.add_argument('--pattern', type=int, help='Pattern index to select before playing')
    tracker_play.add_argument('--row', type=int, help='Starting row (default resumes retained cursor)')
    tracker_play.add_argument('--playlist-index', type=int, help='Starting playlist position in song mode (default resumes retained cursor)')
    tracker_commands.add_parser('stop', help='Stop tracker scheduling and reset its row/playlist position without touching loop audio')
    tracker_commands.add_parser('pause', help='Pause tracker scheduling at its next row without touching loop audio')
    tracker_commands.add_parser('clear', help='Reset the tracker song to one empty pattern')
    tracker_mode = tracker_commands.add_parser('mode', help='Select song or pattern playback mode')
    tracker_mode.add_argument('mode', choices=('song', 'pattern'))
    tracker_select = tracker_commands.add_parser('select', help='Select the pattern shown/played in pattern mode')
    tracker_select.add_argument('index', type=int)
    tracker_playlist = tracker_commands.add_parser('playlist', help='Replace the playlist, e.g. 0,1,2')
    tracker_playlist.add_argument('values', help='Comma or space separated pattern indices')
    tracker_set = tracker_commands.add_parser('set', help='Create or replace one complete pattern')
    tracker_set.add_argument('index', type=int)
    tracker_set.add_argument('--rows', type=int, default=16)
    tracker_set.add_argument('--data', type=strict_json,
        help='Cell object like {"0_0":"ON"} or a compact rows*20 string of .NFMUL codes')
    tracker_cell = tracker_commands.add_parser('cell', help='Set one loop-target cell')
    tracker_cell.add_argument('pattern', type=int); tracker_cell.add_argument('row', type=int)
    tracker_cell.add_argument('column', type=int); tracker_cell.add_argument('command')
    tracker_clear_cell = tracker_commands.add_parser('clear-cell', help='Clear one loop-target cell')
    tracker_clear_cell.add_argument('pattern', type=int); tracker_clear_cell.add_argument('row', type=int)
    tracker_clear_cell.add_argument('column', type=int)
    tracker_add = tracker_commands.add_parser('add', help='Append an empty 16-row pattern')
    tracker_clone = tracker_commands.add_parser('clone', help='Clone a pattern at the end')
    tracker_clone.add_argument('index', type=int)
    tracker_delete = tracker_commands.add_parser('delete', help='Delete a pattern and remap the playlist')
    tracker_delete.add_argument('index', type=int)
    tracker_add_row = tracker_commands.add_parser('add-row', help='Append one row to a pattern')
    tracker_add_row.add_argument('index', type=int)
    tracker_save = tracker_commands.add_parser('save', help='Write the original .trk JSON schema to a file')
    tracker_save.add_argument('path')
    tracker_load = tracker_commands.add_parser('load', help='Import an original .trk JSON song file')
    tracker_load.add_argument('path')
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
    project_import = project_commands.add_parser('import-legacy',
        help='Map a supported legacy .alp into a versioned .aionp archive for the native open transaction')
    project_import.add_argument('--path', required=True, help='Absolute legacy .alp JSON document path')
    project_import.add_argument('--output', required=True, help='Absolute .aionp destination path')
    project_import.add_argument('--overwrite', action='store_true',
                               help='Authorize replacing an existing destination archive')
    raw = commands.add_parser('request', help='Any existing native JSON operation, with unchanged native field conventions')
    raw.add_argument('json', type=strict_json)
    args = parser.parse_args(argv)
    if args.command == 'project' and args.project_action == 'inspect-legacy':
        # Local read-only inventory: no running instance, native request,
        # project transaction or recovery/recent state is involved.
        return inspect_legacy(args.path)
    if args.command == 'project' and args.project_action == 'import-legacy':
        # Local bounded conversion only; the native open transaction consumes
        # the resulting archive and owns all session/recent/recovery changes.
        return legacy_import(args.path, args.output, args.overwrite)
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
    elif args.command == 'tracker':
        action = args.tracker_action
        if action == 'save':
            reply = invoke(endpoint, {'operation': 'tracker', 'action': 'save'})
            if reply.get('ok') and isinstance(reply.get('song'), dict):
                path = Path(args.path).expanduser()
                path.write_text(json.dumps(reply['song'], indent=2), encoding='utf-8')
                return {'ok': True, 'command': 'tracker save', 'path': str(path),
                        'patterns': len(reply['song'].get('patterns') or []),
                        'playlist': reply['song'].get('playlist')}
            return reply
        if action == 'load':
            path = Path(args.path).expanduser()
            data = strict_json(path.read_text(encoding='utf-8'))
            if not isinstance(data, dict):
                raise ValueError('tracker load requires a .trk JSON object')
            reply = invoke(endpoint, {'operation': 'tracker', 'action': 'load', 'song': data})
            if not reply.get('ok'):
                raise ValueError(reply.get('error') or 'Invalid tracker song file')
            return reply
        request = {'operation': 'tracker', 'action': action}
        if action == 'play':
            for key, value in (('mode', args.mode), ('pattern', args.pattern),
                               ('row', args.row), ('playlistIndex', args.playlist_index)):
                if value is not None:
                    request[key] = value
        elif action == 'mode':
            request.update(action='setMode', mode=args.mode)
        elif action == 'select':
            request.update(action='selectPattern', index=args.index)
        elif action == 'playlist':
            request.update(action='setPlaylist',
                           playlist=[int(part) for part in re.split(r'[,\s]+', args.values.strip()) if part])
        elif action == 'set':
            request.update(action='setPattern', index=args.index, rows=args.rows)
            if args.data is not None:
                request['data'] = args.data
        elif action in ('cell', 'clear-cell'):
            request.update(action='setCell' if action == 'cell' else 'clearCell',
                           pattern=args.pattern, row=args.row, column=args.column)
            if action == 'cell':
                request['command'] = args.command
        elif action == 'add':
            request['action'] = 'addPattern'
        elif action == 'clone':
            request.update(action='clonePattern', index=args.index)
        elif action == 'delete':
            request.update(action='deletePattern', index=args.index)
        elif action == 'add-row':
            request.update(action='addRow', index=args.index)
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
    elif args.command == 'drone':
        if args.drone_action == 'user-presets':
            request = {'operation': 'drone', 'action': 'userPresetList'}
        else:
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            if args.drone_action == 'get':
                result = {'ok': True, 'command': 'drone get',
                          'generation': status.get('generation'),
                          'droneCount': status.get('droneCount'),
                          'droneSoloId': status.get('droneSoloId', -1),
                          'drones': status.get('drones', []),
                          'dronePresets': status.get('dronePresets', []),
                          'droneUserPresets': status.get('droneUserPresets', []),
                          'droneUserPresetRevision': status.get('droneUserPresetRevision'),
                          'droneParamRevisions': status.get('droneParamRevisions', []),
                          'droneFreezeStatus': status.get('droneFreezeStatus', {})}
                if args.id is not None:
                    if args.id < 0 or args.id >= len(result['drones']):
                        return {'ok': False, 'error': 'Drone id outside the current inventory'}
                    result['drone'] = result['drones'][args.id]
                return result
            if args.drone_action == 'presets':
                return {'ok': True, 'command': 'drone presets',
                        'generation': status.get('generation'),
                        'presets': status.get('dronePresets', [])}
            if args.drone_action == 'export':
                drones = status.get('drones') or []
                if args.id < 0 or args.id >= len(drones):
                    return {'ok': False, 'error': 'Drone id outside the current inventory'}
                request = {'operation': 'drone', 'action': 'export', 'id': args.id,
                           'filename': args.filename, 'generation': status['generation'],
                           'expiresAt': int(time.time() * 1000) + 4000}
            elif args.drone_action == 'solo':
                drones = status.get('drones') or []
                if args.id < 0 or args.id >= len(drones):
                    return {'ok': False, 'error': 'Drone id outside the current inventory'}
                request = {'operation': 'drone', 'action': 'solo', 'id': args.id,
                           'generation': status['generation'],
                           'expiresAt': int(time.time() * 1000) + 4000}
                if args.state is not None:
                    request['value'] = args.state == 'on'
            elif args.drone_action == 'freeze':
                drones = status.get('drones') or []
                freeze_action = args.freeze_action
                if freeze_action == 'status':
                    result = {'ok': True, 'command': 'drone freeze status',
                              'generation': status.get('generation'),
                              'droneFreezeStatus': status.get('droneFreezeStatus', {})}
                    if 0 <= args.id < len(drones):
                        result['freeze'] = drones[args.id].get('freeze', {})
                    else:
                        return {'ok': False, 'error': 'Drone id outside the current inventory'}
                    return result
                if args.id != 0:
                    return {'ok': False, 'error': 'Spectral freeze is available on DroneId 0 only'}
                if args.id < 0 or args.id >= len(drones):
                    return {'ok': False, 'error': 'Drone id outside the current inventory'}
                request = {'operation': 'drone', 'id': args.id,
                           'generation': status['generation'],
                           'expiresAt': int(time.time() * 1000) + 4000}
                if freeze_action == 'start':
                    request.update(action='freezeStart', source=args.source,
                                   sourceTrack=args.source_track,
                                   regionStart=args.region_start,
                                   morphMs=args.morph_ms)
                    if (args.original_pitch is not None or args.scale is not None
                            or args.midi_note is not None):
                        original = args.original_pitch if args.original_pitch is not None \
                            else (args.scale is None and args.midi_note is None)
                        request['originalPitch'] = bool(original)
                        if args.scale is not None:
                            request['scale'] = args.scale
                        if args.midi_note is not None:
                            request['midiNote'] = args.midi_note
                elif freeze_action == 'stop':
                    request['action'] = 'freezeStop'
                elif freeze_action == 'clear':
                    request['action'] = 'freezeClear'
                else:
                    raise ValueError('Unknown freeze action')
            elif args.drone_action == 'param':
                drones = status.get('drones') or []
                if args.id < 0 or args.id >= len(drones):
                    return {'ok': False, 'error': 'Drone id outside the current inventory'}
                try:
                    value = strict_json(args.value)
                except (ValueError, json.JSONDecodeError):
                    value = args.value
                request = {'operation': 'drone', 'action': 'param', 'id': args.id,
                           'key': args.key, 'value': value,
                           'generation': status['generation'],
                           'expiresAt': int(time.time() * 1000) + 4000}
            elif args.drone_action == 'user-preset-delete':
                library_revision = status.get('droneUserPresetRevision')
                if (not isinstance(library_revision, int) or isinstance(library_revision, bool)
                        or library_revision < 0):
                    return {'ok': False, 'error': 'User preset revision unavailable; refresh state'}
                if args.preset_id < 1:
                    return {'ok': False, 'error': 'Invalid user preset id'}
                request = {'operation': 'drone', 'action': 'userPresetDelete',
                           'presetId': args.preset_id,
                           'expectedLibraryRevision': library_revision,
                           'generation': status['generation'],
                           'expiresAt': int(time.time() * 1000) + 4000}
            elif args.drone_action == 'user-preset-rename':
                library_revision = status.get('droneUserPresetRevision')
                if (not isinstance(library_revision, int) or isinstance(library_revision, bool)
                        or library_revision < 0):
                    return {'ok': False, 'error': 'User preset revision unavailable; refresh state'}
                if args.preset_id < 1:
                    return {'ok': False, 'error': 'Invalid user preset id'}
                request = {'operation': 'drone', 'action': 'userPresetRename',
                           'presetId': args.preset_id, 'name': args.name,
                           'expectedLibraryRevision': library_revision,
                           'generation': status['generation'],
                           'expiresAt': int(time.time() * 1000) + 4000}
            else:
                drones = status.get('drones') or []
                revisions = status.get('droneParamRevisions') or []
                if args.id < 0 or args.id >= len(drones):
                    return {'ok': False, 'error': 'Drone id outside the current inventory'}
                revision = revisions[args.id] if args.id < len(revisions) else None
                if not isinstance(revision, int) or isinstance(revision, bool) or revision < 0:
                    return {'ok': False, 'error': 'Drone parameter revision unavailable; refresh state'}
                if args.drone_action == 'preset':
                    request = {'operation': 'drone', 'action': 'synthPreset', 'id': args.id,
                               'preset': args.name, 'expectedRevision': revision,
                               'generation': status['generation'],
                               'expiresAt': int(time.time() * 1000) + 4000}
                else:
                    library_revision = status.get('droneUserPresetRevision')
                    if (not isinstance(library_revision, int) or isinstance(library_revision, bool)
                            or library_revision < 0):
                        return {'ok': False, 'error': 'User preset revision unavailable; refresh state'}
                    if args.drone_action == 'user-preset-save':
                        request = {'operation': 'drone', 'action': 'userPresetSave',
                                   'id': args.id, 'name': args.name,
                                   'expectedRevision': revision,
                                   'expectedLibraryRevision': library_revision,
                                   'generation': status['generation'],
                                   'expiresAt': int(time.time() * 1000) + 4000}
                    elif args.drone_action == 'user-preset-apply':
                        if args.preset_id < 1:
                            return {'ok': False, 'error': 'Invalid user preset id'}
                        request = {'operation': 'drone', 'action': 'userPresetApply',
                                   'id': args.id, 'presetId': args.preset_id,
                                   'expectedRevision': revision,
                                   'expectedLibraryRevision': library_revision,
                                   'generation': status['generation'],
                                   'expiresAt': int(time.time() * 1000) + 4000}
                    else:
                        raise ValueError('Unknown drone action')
    elif args.command == 'input':
        if args.input_action == 'get':
            request = {'operation': 'snapshot'}
        elif args.input_action == 'presets':
            request = {'operation': 'mixer', 'action': 'presets'}
        else:
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            action = {
                'set': 'set', 'monitor': 'monitor', 'chain': 'chain', 'fx': 'fx',
                'save-preset': 'savePreset', 'apply-preset': 'applyPreset',
                'apply-chain-preset': 'applyChainPreset',
                'rename-preset': 'renamePreset',
                'duplicate-preset': 'duplicatePreset',
                'move-preset': 'movePreset', 'delete-preset': 'deletePreset',
            }[args.input_action]
            request = {'operation': 'mixer', 'action': action,
                       'generation': status['generation']}
            if args.input_action != 'monitor':
                request['inputId'] = args.input_id
            if args.input_action == 'set':
                fields = {}
                if args.source is not None:
                    fields['sourceMode'] = args.source
                for key, value in (('trim', args.trim), ('fader', args.fader),
                                   ('pan', args.pan)):
                    if value is not None:
                        fields[key] = value
                if args.mute is not None:
                    fields['mute'] = args.mute == 'on'
                if args.solo is not None:
                    fields['solo'] = args.solo == 'on'
                if args.capture is not None:
                    fields['loopCaptureTap'] = args.capture
                if not fields:
                    raise ValueError('input set requires at least one strip field')
                request.update(fields)
            elif args.input_action == 'monitor':
                request['monitorLevel'] = args.level
            elif args.input_action == 'chain':
                order = args.order
                request['order'] = order
                mixer = (status.get('mixer') or {})
                inputs = mixer.get('inputs') or []
                strip = inputs[0] if inputs else {}
                hosted_strip = bool(strip.get('hostedEffects'))
                if '[' in order or ']' in order or hosted_strip:
                    request['expiresAt'] = int(time.time() * 1000) + 4000
            elif args.input_action == 'fx':
                request['slot'] = args.slot
                if args.backend is not None:
                    request['backend'] = args.backend
                if args.enabled is not None:
                    request['enabled'] = args.enabled == 'on'
                if args.parameters is not None:
                    request['parameters'] = args.parameters
                if args.preset is not None:
                    request['preset'] = args.preset
                if args.reset:
                    request['reset'] = True
                if args.expected_backend is not None:
                    request['expectedBackend'] = args.expected_backend
                if (args.width_band is None) != (args.width_edge is None):
                    raise ValueError('input fx width requires both --width-band and --width-edge')
                if args.width_band is not None:
                    request['width'] = {'band': args.width_band, 'edge': args.width_edge}
                if not any(key in request for key in
                           ('backend', 'enabled', 'parameters', 'preset', 'reset', 'width')):
                    raise ValueError('input fx requires at least one FX field')
            elif args.input_action == 'save-preset':
                request['name'] = args.name
            elif args.input_action in ('apply-preset', 'apply-chain-preset', 'delete-preset'):
                request['presetId'] = args.preset_id
                if args.input_action in ('apply-preset', 'apply-chain-preset'):
                    mixer = (status.get('mixer') or {})
                    inputs = mixer.get('inputs') or []
                    strip = inputs[0] if inputs else {}
                    hosted_strip = bool(strip.get('hostedEffects'))
                    hosted_preset = False
                    if args.input_action == 'apply-preset':
                        hosted_preset = any(
                            int(p.get('id', 0)) == args.preset_id and bool(p.get('hosted'))
                            for p in (mixer.get('presets') or []))
                    else:
                        hosted_preset = any(
                            int(p.get('id', 0)) == args.preset_id and (
                                bool(p.get('hosted')) or
                                '[' in str(p.get('order', '')) or ']' in str(p.get('order', '')))
                            for p in (mixer.get('presets') or []))
                    if hosted_strip or hosted_preset:
                        request['expiresAt'] = int(time.time() * 1000) + 4000
            elif args.input_action in ('rename-preset', 'duplicate-preset'):
                request['presetId'] = args.preset_id
                request['name'] = args.name
            elif args.input_action == 'move-preset':
                request['presetId'] = args.preset_id
                request['direction'] = args.direction
    elif args.command == 'hosted':
        action = args.hosted_action
        if action in ('formats', 'discover', 'get'):
            request = {'operation': 'hostedInstrument', 'action': action}
            if action == 'discover' and args.paths:
                request['paths'] = args.paths
        else:
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            request = {'operation': 'hostedInstrument',
                       'action': {'load': 'load', 'set-state': 'setState', 'unload': 'unload'}[action],
                       'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
            if action == 'load':
                request.update(format=args.format, identifier=args.identifier,
                               uniqueId=args.unique_id)
                if args.state is not None:
                    request['state'] = args.state
            elif action == 'set-state':
                request['state'] = args.state
    elif args.command == 'hosted-effect':
        action = args.hosted_effect_action
        if action == 'get':
            request = {'operation': 'hostedEffect', 'action': 'get'}
            placement_id = getattr(args, 'placement_id', None)
            if placement_id is not None:
                request['placementId'] = placement_id
        else:
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            request = {'operation': 'hostedEffect',
                       'action': {'set-state': 'setState'}.get(action, action),
                       'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
            if action == 'bypass':
                request['bypass'] = bool(args.bypass)
            elif action == 'set-state':
                request['state'] = args.state
            placement_id = getattr(args, 'placement_id', None)
            if placement_id is not None:
                request['placementId'] = placement_id
    elif args.command == 'plugins':
        action = PLUGIN_ACTION_ALIASES.get(args.plugins_action, args.plugins_action)
        if action == 'list':
            request = {'operation': 'pluginLibrary', 'action': 'list'}
        elif action in ('get-paths', 'scan-state', 'scan-result', 'cancel-scan'):
            request = {'operation': 'pluginLibrary', 'action': PLUGIN_FOLDER_ACTIONS[action]}
        else:
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            request = {'operation': 'pluginLibrary',
                       'action': PLUGIN_FOLDER_ACTIONS.get(action, action),
                       'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
            if action == 'scan':
                if args.paths:
                    request['paths'] = args.paths
                if plugin_scan_is_async(args):
                    request['async'] = True
                    active = status.get('pluginScan') if isinstance(status.get('pluginScan'), dict) else {}
                    if bool(active.get('active')):
                        result = {'ok': False, 'state': 'active',
                                  'error': 'A plugin scan is already running',
                                  'scanState': active}
                        if isinstance(status.get('pluginScanFolders'), list):
                            result['folders'] = status['pluginScanFolders']
                        return result
            elif action == 'add':
                request.update(reference=args.reference, format=args.format,
                               identifier=args.identifier, uniqueId=args.unique_id)
            elif action in ('remove', 'open', 'unload'):
                request['key'] = args.key
                if action == 'unload' and getattr(args, 'placement_id', None) is not None:
                    request['placementId'] = args.placement_id
            elif action == 'bypass':
                request['key'] = args.key
                request['bypass'] = bool(args.bypass)
                if getattr(args, 'placement_id', None) is not None:
                    request['placementId'] = args.placement_id
            elif action == 'rename':
                request['key'] = args.key
                request['reference'] = args.reference
            elif action in ('add-path', 'remove-path'):
                request['path'] = args.path
            elif action == 'scan-folders':
                active = status.get('pluginScan') if isinstance(status.get('pluginScan'), dict) else {}
                if bool(active.get('active')):
                    result = {'ok': False, 'state': 'active',
                              'error': 'A plugin scan is already running',
                              'scanState': active}
                    if isinstance(status.get('pluginScanFolders'), list):
                        result['folders'] = status['pluginScanFolders']
                    return result
    elif args.command == 'chainpreset':
        action = args.chain_preset_action
        if action == 'list':
            request = {'operation': 'mixer', 'action': 'chainPresets'}
        else:
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            generation = status['generation']
            if action == 'save':
                request = {'operation': 'mixer', 'action': 'saveChainPreset',
                           'name': args.name, 'generation': generation}
                if args.sampler is not None:
                    if args.track is not None:
                        raise ValueError('chainpreset save accepts --track or --sampler, not both')
                    request.update(target='sampler', samplerId=args.sampler)
                elif args.track is None:
                    request['inputId'] = 0
                else:
                    request.update(target='loop', track=args.track)
            elif action == 'apply':
                if args.sampler is not None:
                    if args.track is not None:
                        raise ValueError('chainpreset apply accepts --track or --sampler, not both')
                    request = {'operation': 'sampler', 'action': 'chainPresetById',
                               'id': args.sampler, 'presetId': args.preset_id,
                               'generation': generation,
                               'expiresAt': int(time.time() * 1000) + 4000}
                elif args.track is None:
                    request = {'operation': 'mixer', 'action': 'applyUserChainPreset',
                               'inputId': 0, 'presetId': args.preset_id,
                               'generation': generation}
                    mixer = (status.get('mixer') or {})
                    inputs = mixer.get('inputs') or []
                    strip = inputs[0] if inputs else {}
                    hosted = bool(strip.get('hostedEffects'))
                    if not hosted:
                        hosted = any(
                            int(p.get('id', 0)) == args.preset_id and (
                                bool(p.get('hosted')) or
                                '[' in str(p.get('order', '')) or ']' in str(p.get('order', '')))
                            for p in (mixer.get('chainPresets') or []))
                    if hosted:
                        request['expiresAt'] = int(time.time() * 1000) + 4000
                else:
                    request = {'operation': 'signalChain', 'action': 'presetById',
                               'track': args.track, 'presetId': args.preset_id,
                               'generation': generation,
                               'expiresAt': int(time.time() * 1000) + 4000}
            else:
                request = {'operation': 'mixer',
                           'action': {'rename': 'renameChainPreset',
                                      'duplicate': 'duplicateChainPreset',
                                      'move': 'moveChainPreset',
                                      'delete': 'deleteChainPreset'}[action],
                           'presetId': args.preset_id, 'generation': generation}
                if action in ('rename', 'duplicate'):
                    request['name'] = args.name
                if action == 'move':
                    request['direction'] = args.direction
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
    elif args.command == 'reaper':
        path = Path(args.output).expanduser()
        if not path.is_absolute():
            raise ValueError('reaper --output must be absolute')
        status = invoke(endpoint, {'operation': 'snapshot'})
        if not status.get('ok'):
            return status
        if args.reaper_action == 'export':
            request = {'operation': 'reaperExport', 'track': args.track,
                       'output': str(path), 'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
        elif args.reaper_action == 'export-master':
            request = {'operation': 'reaperExportMaster',
                       'output': str(path), 'generation': status['generation'],
                       'overwrite': bool(args.overwrite),
                       'expiresAt': int(time.time() * 1000) + 4000}
        else:
            request = {'operation': 'reaperExportPerformance',
                       'output': str(path), 'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
    elif args.command == 'master':
        if args.master_action == 'record':
            path = Path(args.output).expanduser()
            if not path.is_absolute():
                raise ValueError('master record --output must be absolute')
            if path.suffix.lower() != '.wav':
                raise ValueError('master record --output must end in .wav')
            if path.exists() and not args.overwrite:
                return {'ok': False, 'error': 'Master destination exists; pass --overwrite to authorize replacement'}
            status = invoke(endpoint, {'operation': 'snapshot'})
            if not status.get('ok'):
                return status
            request = {'operation': 'masterRecord', 'action': 'start',
                       'output': str(path), 'overwrite': bool(args.overwrite),
                       'generation': status['generation'],
                       'expiresAt': int(time.time() * 1000) + 4000}
        elif args.master_action == 'save':
            path = Path(args.output).expanduser()
            if not path.is_absolute():
                raise ValueError('master save --output must be absolute')
            if path.suffix.lower() != '.wav':
                raise ValueError('master save --output must end in .wav')
            if path.exists() and not args.overwrite:
                return {'ok': False, 'error': 'Master save destination exists; pass --overwrite to authorize replacement'}
            request = {'operation': 'masterRecord', 'action': 'save',
                       'output': str(path), 'overwrite': bool(args.overwrite),
                       'expiresAt': int(time.time() * 1000) + 4000}
        elif args.master_action == 'stop':
            request = {'operation': 'masterRecord', 'action': 'stop'}
        else:
            request = {'operation': 'masterRecord', 'action': 'status'}
    elif args.command == 'sampler':
        status = invoke(endpoint, {'operation': 'snapshot'})
        if not status.get('ok'):
            return status
        action = args.sampler_action
        request = {'operation': 'sampler', 'action': 'stopAll' if action == 'stopall' else action,
                   'generation': status['generation'],
                   'expiresAt': int(time.time() * 1000) + 4000}
        if action == 'get':
            if args.id is not None:
                request['id'] = args.id
        elif action == 'chain':
            request['id'] = args.id
            chain_action = args.action
            if chain_action == 'get':
                request['action'] = 'chainGet'
            elif chain_action == 'set':
                if args.value is None:
                    raise ValueError('sampler chain set requires an order')
                request['action'] = 'chainSet'
                request['order'] = args.value
            elif chain_action == 'preset':
                if not args.value:
                    raise ValueError('sampler chain preset requires a name')
                request['action'] = 'chainPreset'
                request['preset'] = args.value
            elif chain_action == 'preset-id':
                if args.value is None:
                    raise ValueError('sampler chain preset-id requires a preset ID')
                request['action'] = 'chainPresetById'
                request['presetId'] = int(args.value)
            elif chain_action == 'reset':
                request['action'] = 'chainReset'
            else:
                if not args.value:
                    raise ValueError('sampler chain full requires a factory preset name')
                request['action'] = 'fullPreset'
                request['name'] = args.value
        elif action == 'fx':
            request['id'] = args.id
            request['action'] = 'chainSet'
            request['effect'] = args.effect
            if args.enabled is not None:
                request['enabled'] = args.enabled
            if args.preset is not None:
                if args.effect == 'reverb':
                    request['preset'] = args.preset
                else:
                    try:
                        preset = int(args.preset)
                    except ValueError:
                        raise ValueError('sampler fx --preset must be an integer for ' + args.effect)
                    if preset < 0:
                        raise ValueError('sampler fx --preset must be a non-negative integer')
                    request['preset'] = preset
            if args.values is not None:
                values = json.loads(args.values)
                if not isinstance(values, list):
                    raise ValueError('sampler fx --values must be a JSON array')
                request['values'] = values
            if args.repeat_mode is not None:
                request['repeatMode'] = args.repeat_mode
            if args.repeat_count is not None:
                request['repeatCount'] = args.repeat_count
            if args.reset:
                request['reset'] = True
            if args.engine is not None:
                request['engine'] = args.engine
        elif action != 'stopall':
            request['id'] = args.id
            if action == 'load':
                request['path'] = str(Path(args.path).expanduser().resolve())
            elif action in ('mute', 'loop'):
                if args.value is not None:
                    request['value'] = args.value == 'on'
            elif action in ('speed', 'volume', 'pan'):
                request['value'] = float(args.value)
            elif action == 'name':
                request['value'] = args.value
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
    if args.command == 'input' and args.input_action == 'get' and reply.get('ok'):
        mixer = reply.get('mixer') or {}
        inputs = mixer.get('inputs') or []
        return {'ok': True, 'command': 'input get', 'inputId': 0,
                'generation': reply.get('generation'),
                'mixerVersion': mixer.get('version'),
                'input': inputs[0] if inputs else None,
                'monitorLevel': mixer.get('monitorLevel'),
                'presets': mixer.get('presets', [])}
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
    if args.command == 'master' and args.master_action == 'save' and reply.get('ok'):
        wanted = reply.get('saveId')
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if wanted and observed.get('masterRecordSaveId') == wanted:
                outcome = observed.get('masterRecordSaveOutcome')
                if outcome != 1:
                    if outcome == 2:
                        return dict(reply, ok=True, saveBusy=False,
                                    state=observed.get('masterRecordState', ''),
                                    status=observed.get('masterRecordStatus', ''),
                                    path=observed.get('masterRecordExportPath', ''),
                                    stems=observed.get('masterRecordExportStems', []),
                                    localPath=observed.get('masterRecordPath', ''),
                                    localStems=observed.get('masterRecordStems', []))
                    return dict(reply, ok=False, saveBusy=False,
                                state=observed.get('masterRecordState', ''),
                                status=observed.get('masterRecordStatus', ''),
                                error=observed.get('masterRecordStatus') or 'Master save did not complete',
                                localPath=observed.get('masterRecordPath', ''),
                                localStems=observed.get('masterRecordStems', []))
            time.sleep(.02)
        return dict(reply, ok=False, saveBusy=False,
                    error='Master save outcome is unconfirmed; inspect status before retrying')
    if args.command == 'master' and args.master_action == 'stop' and reply.get('ok'):
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            state = str(observed.get('masterRecordState', ''))
            if state in ('saved', 'failed', 'cancelled'):
                result = dict(reply, stopped=True, state=state,
                              status=observed.get('masterRecordStatus', ''),
                              path=observed.get('masterRecordPath', ''),
                              stems=observed.get('masterRecordStems', []),
                              frames=observed.get('masterRecordFrames', 0),
                              seconds=observed.get('masterRecordSeconds', 0))
                if state != 'saved':
                    result['ok'] = False
                    result['error'] = observed.get('masterRecordStatus') or ('Master recording ended as ' + state)
                return result
            time.sleep(.02)
        return dict(reply, ok=False, stopped=False,
                    error='Master recording outcome is unconfirmed; inspect status before retrying')
    if args.command == 'master' and args.master_action == 'record' and reply.get('ok'):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            state = str(observed.get('masterRecordState', ''))
            if state in ('recording', 'stopping', 'saved', 'failed', 'cancelled'):
                result = dict(reply, state=state, status=observed.get('masterRecordStatus', ''),
                              path=observed.get('masterRecordPath', ''),
                              stems=observed.get('masterRecordStems', []))
                if state in ('failed', 'cancelled'):
                    result['ok'] = False
                    result['error'] = observed.get('masterRecordStatus') or ('Master recording ended as ' + state)
                return result
            time.sleep(.02)
        return dict(reply, ok=False, state='unconfirmed',
                    error='Master recording did not become observable; inspect status before retrying')
    if args.command == 'reaper' and reply.get('ok') and reply.get('queued'):
        wanted = reply.get('requestId')
        multi_media = args.reaper_action in ('export-performance', 'export-master')
        # A complete performance encodes and publishes every loop sequentially,
        # and a completed master take copies every aligned stem; budget for the
        # full multi-file set instead of the single-loop window.
        deadline = time.monotonic() + (300 if multi_media else 30)
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if not observed.get('ok'):
                break
            if observed.get('generation') != request.get('generation'):
                return dict(reply, ok=False, queued=False, exported=False,
                            error='Audio configuration changed before the REAPER export completed')
            if observed.get('reaperExportRequest', 0) > wanted:
                return dict(reply, ok=False, queued=False, exported=False,
                            error='REAPER export outcome was superseded by another export')
            if observed.get('reaperExportRequest') == wanted and not observed.get('reaperExportBusy'):
                state = str(observed.get('reaperExportState', ''))
                if state == 'saved':
                    media = (observed.get('reaperExportMediaPaths') or []) if multi_media \
                        else observed.get('reaperExportMediaPath', '')
                    return dict(reply, queued=False, exported=True, state=state,
                                status=observed.get('reaperExportStatus', ''),
                                project=observed.get('reaperExportProjectPath', ''),
                                media=media)
                return dict(reply, ok=False, queued=False, exported=False, state=state,
                            error=observed.get('reaperExportStatus')
                            or ('REAPER export ended as ' + (state or 'unknown')))
            time.sleep(.01)
        return dict(reply, ok=False, queued=False, exported=False,
                    error='REAPER export outcome is unconfirmed; inspect status before retrying')
    if args.command == 'drone' and getattr(args, 'drone_action', None) == 'freeze' \
            and getattr(args, 'freeze_action', None) in ('start', 'stop', 'clear') and reply.get('ok'):
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            observed = invoke(endpoint, {'operation': 'snapshot'})
            if observed.get('ok') and observed.get('generation') == request.get('generation'):
                state = observed.get('droneFreezeStatus') or {}
                if not state.get('pending'):
                    if state.get('error'):
                        return dict(reply, ok=False, applied=False,
                                    error=state.get('error'), droneFreezeStatus=state)
                    if args.freeze_action == 'start':
                        if state.get('active'):
                            return dict(reply, queued=False, pending=False, applied=True, droneFreezeStatus=state)
                    elif not state.get('active'):
                        return dict(reply, queued=False, pending=False, applied=True, droneFreezeStatus=state)
            time.sleep(.01)
        return dict(reply, ok=False, error='Freeze outcome is unconfirmed; inspect status before retrying')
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
    if args.command == 'plugins':
        canonical = PLUGIN_ACTION_ALIASES.get(args.plugins_action, args.plugins_action)
        async_scan = canonical == 'scan' and plugin_scan_is_async(args)
        if canonical == 'scan-folders' or async_scan:
            if not isinstance(reply, dict) or not reply.get('ok'):
                return plugin_scan_start_result(endpoint, reply)
            if getattr(args, 'no_wait', False):
                return dict(reply, state=plugin_scan_reply_state(reply))
            if canonical == 'scan-folders':
                return wait_plugin_scan_folders(endpoint, args, request, reply)
            return wait_plugin_scan(endpoint, args, request, reply, label='scan')
        if canonical in ('get-paths', 'add-path', 'remove-path', 'scan-state', 'scan-result', 'cancel-scan'):
            if reply.get('ok'):
                return dict(reply, state=plugin_scan_reply_state(reply))
            return reply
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
