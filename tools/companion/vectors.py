#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 tools/companion/vectors.py [--check]
#
# Makes companion/vectors/*.json, the conformance vectors of the Janus Companion Protocol, with the
# reference implementation (jcp.py) and the schemas. With --check nothing is written, and a file
# that differs is an error. companion/vectors/README.md describes the format. Needs grpcio-tools.

import argparse
import atexit
import importlib
import json
import pathlib
import shutil
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
PROTO = ROOT / 'companion/proto'
OUT = ROOT / 'companion/vectors'
sys.path.insert(0, str(HERE))

import jcp  # noqa: E402


def schemas():
    """The v1 messages by name, compiled into a directory of our own."""
    from grpc_tools import protoc
    out = tempfile.mkdtemp(prefix='jcp-')
    atexit.register(shutil.rmtree, out, ignore_errors=True)
    files = sorted(str(p.relative_to(PROTO)) for p in PROTO.glob('janus/companion/v1/*.proto'))
    if protoc.main(['protoc', f'-I{PROTO}', f'--python_out={out}', *files]) != 0:
        sys.exit('protoc failed')
    sys.path.insert(0, out)
    found = {}
    for f in files:
        module = importlib.import_module(f[:-len('.proto')].replace('/', '.') + '_pb2')
        for name in module.DESCRIPTOR.message_types_by_name:
            found[name] = getattr(module, name)
    return found


def message(size, kind=jcp.Kind.REQUEST, service=1, method=1, number=1):
    """A message of size bytes whose payload counts up, so that a lost byte shows."""
    payload = bytes(i & 0xff for i in range(size - jcp.HEADER.size))
    return jcp.encode_message(jcp.Message(kind, 0, service, method, number, payload))


def data(sequence, payload, start=False, end=False, channel=0):
    return bytes((jcp.control(jcp.Packet.DATA, start, end, channel), sequence & 0xff)) + payload


def first(length, payload):
    return length.to_bytes(4, 'little') + payload


def receive(name, packets, window=jcp.FIRST_WINDOW, max_message=jcp.FIRST_MAX_MESSAGE, start_at=0):
    """What a receiver makes of packets, by the reference implementation."""
    end = jcp.Endpoint(512)
    end.into.window, end.into.max_message, end.into.next = window, max_message, start_at
    case = {'name': name, 'window': window, 'max_message': max_message, 'next': start_at,
            'packets': [p.hex() for p in packets], 'messages': [], 'credits': [], 'close': None}
    for i, p in enumerate(packets):
        try:
            got = end.receive(p)
        except jcp.Close as c:
            assert i == len(packets) - 1, f'{name}: closes before its last packet'
            case['close'] = ('received ' if c.received else '') + c.reason.name
            break
        if got:
            case['messages'].append({'channel': got[0], 'hex': got[1].hex()})
        credit = end.into.credit()
        if credit:
            case['credits'].append({'after': i, 'hex': credit.hex()})
    return case


def send(name, packet_size, queue, credits, window=jcp.FIRST_WINDOW, max_message=4096):
    """What a sender puts out for the messages queued, and after each credit it gets."""
    out = jcp.Sender(packet_size)
    out.window, out.max_message = window, max_message
    for channel, m in queue:
        out.queue(m, channel)
    steps = [{'packets': [p.hex() for p in out.packets()]}]
    close = None
    for sequence, new_window in credits:
        step = {'credit': bytes((jcp.control(jcp.Packet.CREDIT), sequence, new_window)).hex()}
        try:
            out.credit(sequence, new_window)
        except jcp.Close as c:
            close = c.reason.name
            steps.append(step)
            break
        step['packets'] = [p.hex() for p in out.packets()]
        steps.append(step)
    return {'name': name, 'packet_size': packet_size, 'window': window,
            'max_message': max_message,
            'queue': [{'channel': c, 'hex': m.hex()} for c, m in queue], 'steps': steps,
            'close': close}


def split(size, m, sequence=0, channel=0):
    out = jcp.Sender(size)
    out.window, out.sent, out.credited = 127, sequence, sequence
    out.max_message = 1 << 20
    out.queue(m, channel)
    return list(out.packets())


def packet_vectors():
    small, exact, large = message(8), message(14), message(200)
    whole = data(0, first(8, small), True, True)
    alternating = [data(0, first(40, message(40)[:14]), True, False, 1),
                   data(1, first(8, small), True, True, 0),
                   data(2, message(40)[14:], False, True, 1)]
    into = [
        receive('one packet, no payload', [whole]),
        receive('fills a packet of 20 exactly', split(20, exact)),
        receive('eleven or more packets of 20', split(20, large)),
        receive('one packet of 244', split(244, large)),
        receive('two channels alternate', alternating),
        receive('START without message bytes', [data(0, first(8, b''), True),
                                                data(1, small, False, True)]),
        receive('the number wraps', split(20, large, 250), start_at=250),
        receive('a window of 1 credits every packet', split(20, message(30)), window=1),
        receive('a window of 5 credits every third', split(20, large), window=5),
        receive('the longest message', split(244, message(1024))),
        receive('one byte longer than the longest',
                split(244, message(1025))[:1]),
        receive('END one byte short', [data(0, first(9, small), True, True)]),
        receive('one byte more than the length', [data(0, first(7, small), True, True)]),
        receive('more than the length before END', [data(0, first(7, small), True)]),
        receive('a packet is missing', [split(20, large)[0], split(20, large)[2]]),
        receive('a packet comes twice', [split(20, large)[0]] * 2),
        receive('the first number is not 0', [data(1, first(8, small), True, True)]),
        receive('START inside a message', [data(0, first(40, message(40)[:14]), True),
                                           data(1, first(8, small), True, True)]),
        receive('no START', [data(0, small, False, True)]),
        receive('an empty fragment', [data(0, first(8, b''), True), data(1, b'', False, False)]),
        receive('a length cut short', [data(0, b'\x08\x00\x00', True, True)]),
        receive('channel 2', [data(0, first(8, small), True, True, 2)]),
        receive('kind 3', [bytes((0xc0, 0, 0))]),
        receive('one byte', [b'\x30']),
        receive('CREDIT without a window', [bytes((0x40, 0))]),
        receive('CREDIT with a window of 0', [bytes((0x40, 0xff, 0))]),
        receive('CREDIT with a channel', [bytes((0x41, 0xff, 4))]),
        receive('CREDIT for nothing sent yet', [bytes((0x40, 0, 4))]),
        receive('CREDIT that covers nothing new, with bytes of a later version',
                [bytes((0x40, 0xff, 4, 9, 9)), whole]),
        receive('CLOSE', [jcp.close_packet(jcp.Reason.RESTART)]),
        receive('CLOSE with a reason of a later version', [bytes((0x80, 0, 200, 1))]),
    ]
    out = [
        send('one packet, no payload', 20, [(0, small)], []),
        send('fills a packet of 20 exactly', 20, [(0, exact)], []),
        send('stops at the window and goes on', 20, [(0, large)], [(1, 4), (3, 4), (7, 4), (11, 4)]),
        send('channel 0 passes channel 1', 20, [(1, message(60)), (0, exact)], []),
        send('messages of a channel keep their order', 20, [(0, message(30)), (0, small)], []),
        send('a wider window', 64, [(0, message(1024))], [(3, 8), (11, 16)]),
        send('a narrower window', 20, [(0, large)], [(3, 1), (4, 1), (5, 2)]),
        send('a credit that covers nothing new', 20, [(0, large)], [(1, 4), (1, 4)]),
        send('a credit for the future', 20, [(0, large)], [(4, 4)]),
        send('a credit for the past', 20, [(0, large)], [(2, 4), (1, 4)]),
    ]
    return {'receive': into, 'send': out}


# Every method and event, with values that show the encoding: (name, kind, status,
# service, method, request number, message, fields)
R, A, E = jcp.Kind.REQUEST, jcp.Kind.RESPONSE, jcp.Kind.EVENT
S = jcp.Service
LIMITS = {'max_message': 4096, 'window': 16, 'max_requests': 4}
SETTINGS = {'display': {'brightness': 40, 'raise_to_wake': True, 'timeout_s': 10},
            'locale': {'language': 'zh', 'hour12': False, 'automatic': True},
            'device': {'name': 'Janus Watch'}, 'goals': {'steps': 8000},
            'time': {'automatic': True},
            'quiet': {'automatic': True, 'from_min': 1320, 'to_min': 420},
            'haptics': {'on': True},
            'sit': {'on': True, 'interval_min': 60, 'from_min': 540, 'to_min': 1260}}
# Of a watch with a heart rate sensor
HEART_SETTINGS = {**SETTINGS, 'heart': {'on': True}}
# A track with everything there is of one, while the watch follows
TRACK = {'status': 'MEDIA_STATUS_TRACK', 'playing': True, 'title': 'Wind by the Sea',
         'artist': 'Sam Lee', 'player': 'Music', 'position_ms': 84000, 'duration_ms': 238000,
         'rate_percent': 100, 'volume': 60, 'can_next': True, 'can_previous': True, 'cover': 7,
         'line': '风从海上来'}
MESSAGES = [
    ('Hello', R, 0, S.CORE, 1, 1, 'HelloRequest',
     {'major': 1, 'limits': LIMITS, 'phone': {'platform': 'PLATFORM_ANDROID', 'name': 'Pixel',
                                             'app': 'Janus', 'app_version': '1.0.0'},
      'services': [{'id': 5, 'version': 1}]}),
    ('Hello answered', A, 0, S.CORE, 1, 1, 'HelloResponse',
     {'major': 1, 'limits': {'max_message': 2048, 'window': 8, 'max_requests': 4},
      'device': {'model': 'QEMU MPS2-AN521', 'firmware': '0.0.1-1a2b3c4', 'name': 'Janus Watch'},
      'services': [{'id': 1, 'version': 1, 'features': 1}, {'id': 2, 'version': 1},
                   {'id': 3, 'version': 1}, {'id': 4, 'version': 1}]}),
    ('Hello answered, the watch knows its JBM', A, 0, S.CORE, 1, 2, 'HelloResponse',
     {'major': 1, 'limits': {'max_message': 2048, 'window': 8, 'max_requests': 4},
      'device': {'model': 'QEMU MPS2-AN521', 'firmware': '0.0.2', 'name': 'Janus Watch',
                 'boot_manager': '0.0.1-1a2b3c4+debug'},
      'services': [{'id': 1, 'version': 1, 'features': 1}, {'id': 2, 'version': 1},
                   {'id': 3, 'version': 1}, {'id': 4, 'version': 1}]}),
    ("Hello answered, the watch gives the heart rate's history", A, 0, S.CORE, 1, 3,
     'HelloResponse',
     {'major': 1, 'limits': {'max_message': 2048, 'window': 8, 'max_requests': 4},
      'device': {'model': 'QEMU MPS2-AN521', 'firmware': '0.0.3', 'name': 'Janus Watch'},
      'services': [{'id': 1, 'version': 1, 'features': 1}, {'id': 2, 'version': 1},
                   {'id': 3, 'version': 2}, {'id': 4, 'version': 1}]}),
    ('Subscribe', R, 0, S.CORE, 2, 2, 'SubscribeRequest',
     {'subscriptions': [{'service': 1, 'min_interval_ms': 60000},
                        {'service': 3, 'min_interval_ms': 1000}]}),
    ('Subscribe answered', A, 0, S.CORE, 2, 2, 'SubscribeResponse',
     {'subscriptions': [{'service': 1, 'min_interval_ms': 60000},
                        {'service': 3, 'min_interval_ms': 1000}]}),
    ('Subscribe to nothing', R, 0, S.CORE, 2, 3, 'SubscribeRequest', {}),
    ('Ping', R, 0, S.CORE, 3, 4, 'Ping', {'data': 'AAECAw=='}),
    ('Forget', R, 0, S.CORE, 4, 5, None, {}),
    ('GetBattery', R, 0, S.DEVICE, 1, 6, None, {}),
    ('GetBattery answered', A, 0, S.DEVICE, 1, 6, 'Battery',
     {'percent': 100, 'state': 'CHARGE_STATE_FULL', 'external_power': True}),
    ('GetBattery, an empty battery and no word of the charger', A, 0, S.DEVICE, 1, 7, 'Battery',
     {}),
    ('BatteryChanged', E, 0, S.DEVICE, 0x8001, 0, 'Battery',
     {'percent': 57, 'state': 'CHARGE_STATE_NOT_CHARGING', 'external_power': False}),
    ('Locate', R, 0, S.DEVICE, 2, 8, 'LocateRequest', {'duration_s': 10}),
    ('LocateChanged, it begins', E, 0, S.DEVICE, 0x8002, 0, 'Locating', {'remaining_s': 10}),
    ('LocateChanged, the watch was found', E, 0, S.DEVICE, 0x8002, 0, 'Locating', {}),
    ('SetTime', R, 0, S.TIME, 1, 9, 'SetTimeRequest',
     {'unix_ms': '1798094700123', 'zone': 'Asia/Shanghai', 'utc_offset_min': 480}),
    ('SetTime, west of Greenwich', R, 0, S.TIME, 1, 10, 'SetTimeRequest',
     {'unix_ms': '1798094700999', 'zone': 'America/St_Johns', 'utc_offset_min': -210}),
    ('SetTime answered', A, 0, S.TIME, 1, 9, 'SetTimeResponse',
     {'correction_ms': '-1250', 'zone_known': True}),
    ('GetTime answered', A, 0, S.TIME, 2, 11, 'Time',
     {'unix_ms': '1798094700000', 'zone': 'Asia/Shanghai', 'utc_offset_min': 480}),
    ('GetToday answered', A, 0, S.ACTIVITY, 1, 12, 'Today',
     {'day': 20261224, 'steps': 6420, 'step_goal': 8000,
      'heart': {'bpm': 72, 'measured_at': 1798094400}}),
    ('TodayChanged, no step yet', E, 0, S.ACTIVITY, 0x8001, 0, 'Today',
     {'day': 20261224, 'steps': 0, 'step_goal': 8000}),
    ('ReadHistory', R, 0, S.ACTIVITY, 2, 13, 'ReadHistoryRequest',
     {'from': 1798092000, 'limit': 100}),
    ('ReadHistory answered', A, 0, S.ACTIVITY, 2, 13, 'ReadHistoryResponse',
     {'history_id': 3405691582, 'bucket_s': 900,
      'buckets': [{'start': 1798092000, 'steps': 412, 'utc_offset_min': 480},
                  {'start': 1798093800, 'steps': 96, 'utc_offset_min': -210}],
      'covered_until': 1798094700, 'next': 1798093800, 'more': False}),
    ('ReadHistory, nothing there', A, 0, S.ACTIVITY, 2, 14, 'ReadHistoryResponse',
     {'history_id': 7, 'bucket_s': 900, 'covered_until': 1798094700, 'next': 1798094700}),
    ('ReadHeartHistory', R, 0, S.ACTIVITY, 3, 32, 'ReadHistoryRequest', {'from': 1798092000}),
    ('ReadHeartHistory answered, there is more', A, 0, S.ACTIVITY, 3, 32,
     'ReadHeartHistoryResponse',
     {'history_id': 3405691582, 'bucket_s': 900,
      'buckets': [{'start': 1798092000, 'utc_offset_min': 480, 'low': 58, 'high': 74, 'mean': 63,
                   'count': 4, 'resting': 59},
                  {'start': 1798092900, 'utc_offset_min': -210, 'low': 96, 'high': 131,
                   'mean': 112, 'count': 2}],
      'covered_until': 1798093800, 'next': 1798093800, 'more': True}),
    ('ReadHeartHistory answered, the last page', A, 0, S.ACTIVITY, 3, 33,
     'ReadHeartHistoryResponse',
     {'history_id': 3405691582, 'bucket_s': 900,
      'buckets': [{'start': 1798093800, 'utc_offset_min': 480, 'low': 200, 'high': 210,
                   'mean': 205, 'count': 15}],
      'covered_until': 1798093800, 'next': 1798093800,
      'resting': [{'day': 20261224, 'bpm': 57}, {'day': 20261222, 'bpm': 61}]}),
    ('ReadHeartHistory, nothing there', A, 0, S.ACTIVITY, 3, 34, 'ReadHeartHistoryResponse',
     {'history_id': 7, 'bucket_s': 900, 'covered_until': 1798094700, 'next': 1798094700}),
    ('ReadHeartHistory, a watch without the sensor', A, jcp.Status.NOT_FOUND, S.ACTIVITY, 3, 35,
     None, {}),
    ('GetSettings answered', A, 0, S.SETTINGS, 1, 15, 'GetSettingsResponse',
     {'settings': SETTINGS, 'languages': [{'code': 'en', 'name': 'English'},
                                          {'code': 'zh', 'name': '简体中文'}]}),
    ('GetSettings answered, the watch has a heart rate sensor', A, 0, S.SETTINGS, 1, 36,
     'GetSettingsResponse',
     {'settings': HEART_SETTINGS, 'languages': [{'code': 'en', 'name': 'English'}]}),
    ('SetSettings, one value, and that one 0', R, 0, S.SETTINGS, 2, 16, 'Settings',
     {'display': {'timeout_s': 0}}),
    ('SetSettings, the user sets the clock', R, 0, S.SETTINGS, 2, 19, 'Settings',
     {'time': {'automatic': False}}),
    ("SetSettings, the phone's language", R, 0, S.SETTINGS, 2, 21, 'Settings',
     {'locale': {'language': 'zh'}}),
    ('SetSettings, the user chooses a language', R, 0, S.SETTINGS, 2, 22, 'Settings',
     {'locale': {'language': 'en', 'automatic': False}}),
    ('SetSettings, no Do Not Disturb by itself, from midnight on if it is turned on again', R, 0,
     S.SETTINGS, 2, 23, 'Settings', {'quiet': {'automatic': False, 'from_min': 0}}),
    ('SetSettings, a reminder every two hours', R, 0, S.SETTINGS, 2, 24, 'Settings',
     {'sit': {'on': True, 'interval_min': 120}}),
    ('SetSettings, no heart rate through the day', R, 0, S.SETTINGS, 2, 37, 'Settings',
     {'heart': {'on': False}}),
    ('SettingsChanged', E, 0, S.SETTINGS, 0x8001, 0, 'Settings', SETTINGS),
    ('Ring', R, 0, S.PHONE, 1, 1, 'RingRequest', {'duration_s': 30}),
    ('Ring answered', A, 0, S.PHONE, 1, 1, None, {}),
    ('SetState', R, 0, S.MEDIA, 1, 25, 'MediaState', TRACK),
    ('SetState answered', A, 0, S.MEDIA, 1, 25, None, {}),
    ('SetState, paused, and the phone lets nobody set the volume', R, 0, S.MEDIA, 1, 26,
     'MediaState', {'status': 'MEDIA_STATUS_TRACK', 'title': 'Wind by the Sea',
                    'position_ms': 84000}),
    ('SetState, a volume of 0', R, 0, S.MEDIA, 1, 27, 'MediaState',
     {'status': 'MEDIA_STATUS_TRACK', 'title': 'Radio', 'playing': True, 'volume': 0}),
    ('SetState, nothing plays', R, 0, S.MEDIA, 1, 28, 'MediaState',
     {'status': 'MEDIA_STATUS_NOTHING'}),
    ("SetState, the phone's user has not allowed it", R, 0, S.MEDIA, 1, 29, 'MediaState',
     {'status': 'MEDIA_STATUS_NOT_ALLOWED'}),
    ('Command, play', R, 0, S.MEDIA, 2, 2, 'MediaCommand', {'action': 'MEDIA_ACTION_PLAY'}),
    ('Command, pause', R, 0, S.MEDIA, 2, 3, 'MediaCommand', {'action': 'MEDIA_ACTION_PAUSE'}),
    ('Command, next', R, 0, S.MEDIA, 2, 4, 'MediaCommand', {'action': 'MEDIA_ACTION_NEXT'}),
    ('Command, previous', R, 0, S.MEDIA, 2, 5, 'MediaCommand',
     {'action': 'MEDIA_ACTION_PREVIOUS'}),
    ('Command, a volume', R, 0, S.MEDIA, 2, 6, 'MediaCommand',
     {'action': 'MEDIA_ACTION_VOLUME', 'value': 45}),
    ('Command, no sound at all', R, 0, S.MEDIA, 2, 7, 'MediaCommand',
     {'action': 'MEDIA_ACTION_VOLUME'}),
    ('Command answered', A, 0, S.MEDIA, 2, 2, None, {}),
    ('Command, the user has not allowed it', A, jcp.Status.DENIED, S.MEDIA, 2, 3, None, {}),
    ('Command, no track', A, jcp.Status.NOT_FOUND, S.MEDIA, 2, 4, None, {}),
    ('Follow', R, 0, S.MEDIA, 3, 8, 'FollowRequest',
     {'on': True, 'cover_edge': 200, 'cover_bytes': 32768}),
    ('Follow, nobody looks any more', R, 0, S.MEDIA, 3, 9, 'FollowRequest',
     {'cover_edge': 200, 'cover_bytes': 32768}),
    ('Follow answered', A, 0, S.MEDIA, 3, 8, None, {}),
    ('ReadCover, the first piece', R, 0, S.MEDIA, 4, 10, 'ReadCoverRequest',
     {'cover': 7, 'size': 2030}),
    ('ReadCover, the next one', R, 0, S.MEDIA, 4, 11, 'ReadCoverRequest',
     {'cover': 7, 'offset': 2030, 'size': 2030}),
    ('ReadCover answered', A, 0, S.MEDIA, 4, 10, 'ReadCoverResponse',
     {'total': 9000, 'data': 'AAECAwQFBgc='}),
    ('ReadCover, another cover by now', A, jcp.Status.NOT_FOUND, S.MEDIA, 4, 11, None, {}),
    ('BeginUpdate', R, 0, S.UPDATE, 1, 30, None, {}),
    ('BeginUpdate answered', A, 0, S.UPDATE, 1, 30, 'BeginUpdateResponse',
     {'key': 'AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=', 'boot_address': 'wBEiM0RV',
      'valid_s': 600}),
    ('BeginUpdate answered, and no telling where the boot manager is', A, 0, S.UPDATE, 1, 31,
     'BeginUpdateResponse', {'key': 'QEFCQ0RFRkdISUpLTE1OT1BRUlNUVVZXWFlaW1xdXl8=', 'valid_s': 600}),
    ('refused', A, jcp.Status.INVALID, S.TIME, 1, 17, 'ErrorDetail',
     {'message': 'year 1970'}),
    ('SetTime while the user does', A, jcp.Status.DENIED, S.TIME, 1, 20, None, {}),
    ("the phone's language after the user has chosen", A, jcp.Status.DENIED, S.SETTINGS, 2, 21,
     None, {}),
    ('unknown method', A, jcp.Status.UNKNOWN, S.TIME, 99, 18, None, {}),
]
# What a receiver of that message has to make of bytes that no encoder above would send
ODD = [
    ('a field of a later version', 'LocateRequest', '080a' + '9a060568656c6c6f', {'duration_s': 10}),
    ('an enum value of a later version', 'Battery', '08321063', {'percent': 50}),
    ('fields out of order, one of them twice', 'ReadHistoryRequest', '1064' + '0801' + '0802',
     {'from': 2, 'limit': 100}),
    ('a field cut short', 'SetTimeRequest', '0880', None),
    ('a text longer than its bytes', 'SetTimeRequest', '12054142', None),
    ('a zone of 32 bytes', 'SetTimeRequest', '1220' + '41' * 32, None),
    ('a title of 95 bytes', 'MediaState', '0803' + '1a5f' + '41' * 95,
     {'status': 'MEDIA_STATUS_TRACK', 'title': 'A' * 95}),
    ('a title of 96 bytes', 'MediaState', '0803' + '1a60' + '41' * 96, None),
    ('an artist of 64 bytes', 'MediaState', '0803' + '2240' + '41' * 64, None),
    ("a player's name of 32 bytes", 'MediaState', '0803' + '2a20' + '41' * 32, None),
    ('a line of 128 bytes', 'MediaState', '0803' + '6a8001' + '41' * 128, None),
    ('a title cut within a character', 'MediaState', '0803' + '1a02' + 'e6b5', None),
]


def hello(services, **more):
    return {'major': 1, 'limits': {'max_message': 4096, 'window': 32, 'max_requests': 4},
            'phone': {'platform': 'PLATFORM_ANDROID', 'name': 'Pixel 10', 'app': 'Janus',
                      'app_version': '1.0.0'}, 'services': services, **more}


def computer():
    return {'platform': 'PLATFORM_DESKTOP', 'name': 'Workbench', 'app': 'tests'}


# A phone's Hello, and the features that a watch has of this phone then
RING = {'id': 5, 'version': 1}
MEDIA = {'id': 0x11, 'version': 1}
HELLOS = [
    # Byte for byte, but for the phone's name; the one after it too
    ('the released app 0.0.1',
     hello([RING], phone={'platform': 'PLATFORM_ANDROID', 'name': 'Pixel 10', 'app': 'Janus',
                          'app_version': '0.0.1'}), ['ring']),
    ('the released app 0.0.2',
     hello([RING, MEDIA], phone={'platform': 'PLATFORM_ANDROID', 'name': 'Pixel 10',
                                 'app': 'Janus', 'app_version': '0.0.2'}), ['ring', 'media']),
    ('an app that serves nothing but media', hello([MEDIA]), ['media']),
    ('a phone that lists nothing', hello([]), []),
    ('an app of a high version that lists nothing',
     hello([], minor=9, phone={'platform': 'PLATFORM_ANDROID', 'name': 'Pixel 10', 'app': 'Janus',
                               'app_version': '99.0.0'}), []),
    ('an app of a low version that lists the service',
     hello([RING], phone={'platform': 'PLATFORM_ANDROID', 'name': 'Pixel 10', 'app': 'Janus',
                          'app_version': '0.0.0'}), ['ring']),
    ('a service without a version', hello([{'id': 5}]), []),
    ('a later version of a service, with bits of its own',
     hello([{'id': 5, 'version': 7, 'features': 0xffffffff}]), ['ring']),
    ('a service twice, first without a version', hello([{'id': 5}, RING]), ['ring']),
    ('a service twice, then without a version', hello([RING, {'id': 5}]), ['ring']),
    ('a service at the end of a full list',
     hello([{'id': 0x7000 + i, 'version': 1} for i in range(15)] + [RING]), ['ring']),
    ('only services that the watch does not know',
     hello([{'id': 0x7001, 'version': 1}, {'id': 0x7fff, 'version': 3, 'features': 1}]), []),
    ("a number that ends like a service's", hello([{'id': 0x10005, 'version': 1}]), []),
    ('a version that ends in zeros', hello([{'id': 5, 'version': 0x10000}]), ['ring']),
    ('a computer that lists the service', hello([RING], phone=computer()), ['ring']),
    ('a computer that lists nothing', hello([], phone=computer()), []),
    ('a phone that says nothing of itself',
     {'major': 1, 'limits': LIMITS, 'services': [RING]}, ['ring']),
]


def feature_vectors(types):
    from google.protobuf import json_format
    hellos = []
    for name, fields, features in HELLOS:
        built = json_format.ParseDict(fields, types['HelloRequest']())
        assert jcp.features_of(built.services) == features, name
        raw = jcp.encode_message(jcp.Message(R, 0, S.CORE, 1, 1,
                                             built.SerializeToString(deterministic=True)))
        hellos.append({'name': name, 'features': features, 'hex': raw.hex(),
                       'payload': json_format.MessageToDict(built, preserving_proto_field_name=True)})
    return {'features': [{'name': f.name, 'service': int(f.service), 'version': f.version,
                          'features': f.features} for f in jcp.FEATURES], 'hellos': hellos}


def message_vectors(types):
    from google.protobuf import json_format
    messages = []
    for name, kind, status, service, method, number, kind_of, fields in MESSAGES:
        payload = b''
        if kind_of:
            built = json_format.ParseDict(fields, types[kind_of]())
            payload = built.SerializeToString(deterministic=True)
            fields = json_format.MessageToDict(built, preserving_proto_field_name=True)
        raw = jcp.encode_message(jcp.Message(kind, status, service, method, number, payload))
        messages.append({'name': name, 'kind': kind.name, 'status': jcp.Status(status).name,
                         'service': int(service), 'method': method, 'id': number,
                         'type': kind_of, 'payload': fields, 'hex': raw.hex()})
    odd = [{'name': name, 'type': kind_of, 'hex': raw, 'payload': fields}
           for name, kind_of, raw, fields in ODD]
    return {'messages': messages, 'odd_payloads': odd}


def main():
    args = argparse.ArgumentParser()
    args.add_argument('--check', action='store_true')
    check = args.parse_args().check
    failed = False
    types = schemas()
    for name, made in (('packets', packet_vectors()), ('messages', message_vectors(types)),
                       ('features', feature_vectors(types))):
        path = OUT / f'{name}.json'
        text = json.dumps(made, indent=1, ensure_ascii=False) + '\n'
        if not check:
            OUT.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding='utf-8')
        elif not path.exists() or path.read_text(encoding='utf-8') != text:
            print(f'{path.relative_to(ROOT)}: differs from what tools/companion/vectors.py makes')
            failed = True
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
