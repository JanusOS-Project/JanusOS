#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 tests/companion/gen_vectors.py OUT.c
#
# The conformance vectors, companion/vectors/*.json, as C tables for test_vectors.c (vectors.h has
# their types). The values of the messages become initializers of the C types that nanopb makes from
# the schemas, whose fields come from the same schemas here. Needs grpcio-tools.

import base64
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / 'tools/companion'))

import jcp  # noqa: E402
import vectors  # noqa: E402

# The types whose list or bytes the firmware does not keep, but hands through a function
HISTORIES = {'ReadHistoryResponse': 'history', 'ReadHeartHistoryResponse': 'heart'}
COVER = 'ReadCoverResponse'


def string(s):
    """A C string of any UTF-8, in ASCII."""
    out = ''.join(chr(b) if 32 <= b < 127 and chr(b) not in '"\\?' else f'\\{b:03o}'
                  for b in s.encode())
    return f'"{out}"'


class Tables:
    """The arrays that the tables point to, each written before it is used."""

    def __init__(self):
        self.lines = []
        self.count = 0

    def array(self, kind, items):
        if not items:
            return 'NULL, 0'
        self.count += 1
        name = f's_{self.count}'
        self.lines.append(f'static const {kind} {name}[] = {{ {", ".join(items)} }};')
        return f'{name}, {len(items)}'

    def octets(self, text):
        """A struct vector_bytes of hexadecimal."""
        return f'{{ {self.array("uint8_t", [str(b) for b in bytes.fromhex(text)])} }}'

    def value(self, kind, initializer):
        self.count += 1
        name = f's_{self.count}'
        self.lines.append(f'static const {kind} {name} = {initializer};')
        return f'&{name}'

    def add(self, name, kind, items):
        self.lines.append(f'const struct {kind} {name}[] = {{\n\t' + ',\n\t'.join(items) + ',\n};')
        self.lines.append(f'const size_t {name}_count = {len(items)};')


def scalar(field, value):
    if field.type == field.TYPE_ENUM:
        return f'jcp_{value}'
    if field.type == field.TYPE_STRING:
        return string(value)
    if field.type == field.TYPE_BYTES:
        raw = base64.b64decode(value)
        return f'{{ {len(raw)}, {{ {", ".join(str(b) for b in raw)} }} }}'
    if field.type == field.TYPE_BOOL:
        return 'true' if value else 'false'
    if field.type == field.TYPE_MESSAGE:
        return initializer(field.message_type, value)
    return f'{value}{"LL" if field.cpp_type == field.CPPTYPE_INT64 else "ULL"}' \
        if field.cpp_type in (field.CPPTYPE_INT64, field.CPPTYPE_UINT64) else str(value)


def initializer(message_type, value):
    """A protobuf message in JSON form as nanopb's struct."""
    out = []
    for name, v in value.items():
        field = message_type.fields_by_name[name]
        if field.is_repeated:
            out.append(f'.{name}_count = {len(v)}')
            out.append(f'.{name} = {{ {", ".join(scalar(field, item) for item in v)} }}')
            continue
        if field.has_presence:
            out.append(f'.has_{name} = true')
        out.append(f'.{name} = {scalar(field, v)}')
    return f'{{ {", ".join(out) if out else "0"} }}'


def payload(tables, types, kind, value):
    """The initializers of a struct vector_payload."""
    if kind is None or value is None:
        return '0'
    message_type = types[kind].DESCRIPTOR
    if kind == COVER:
        data = tables.octets(base64.b64decode(value.get('data', '')).hex())
        v = tables.value('struct vector_cover', f'{{ {value.get("total", 0)}, {data} }}')
        return f'.cover = {v}'
    if kind not in HISTORIES:
        v = tables.value(f'jcp_{kind}', initializer(message_type, value))
        return f'.type = jcp_{kind}_fields, .size = sizeof(jcp_{kind}), .value = {v}'
    bucket = message_type.fields_by_name['buckets'].message_type
    rest = {k: v for k, v in value.items() if k != 'buckets'}
    buckets = tables.array(f'jcp_{bucket.name}',
                           [initializer(bucket, b) for b in value.get('buckets', [])])
    member = HISTORIES[kind]
    v = tables.value(f'struct vector_{member}',
                     f'{{ {initializer(message_type, rest)}, {buckets} }}')
    return f'.{member} = {v}'


def close_of(text):
    """The members close and received."""
    if text is None:
        return '-1, false'
    received = text.startswith('received ')
    return f'{int(jcp.Reason[text.split()[-1]])}, {"true" if received else "false"}'


def messages_of(tables, items):
    return tables.array('struct vector_message',
                        [f'{{ {m["channel"]}, {tables.octets(m["hex"])} }}' for m in items])


def packet_tables(tables, made):
    items = []
    for c in made['receive']:
        packets = tables.array('struct vector_bytes', [tables.octets(p) for p in c['packets']])
        messages = messages_of(tables, c['messages'])
        credits = tables.array('struct vector_credit',
                               [f'{{ {k["after"]}, {tables.octets(k["hex"])} }}'
                                for k in c['credits']])
        items.append(f'{{ {string(c["name"])}, {c["window"]}, {c["next"]}, {c["max_message"]}, '
                     f'{packets}, {messages}, {credits}, {close_of(c["close"])} }}')
    tables.add('vector_receives', 'vector_receive', items)
    items = []
    for c in made['send']:
        queue = messages_of(tables, c['queue'])
        steps = []
        for s in c['steps']:
            credit = tables.octets(s['credit']) if 'credit' in s else '{ NULL, 0 }'
            packets = tables.array('struct vector_bytes',
                                   [tables.octets(p) for p in s.get('packets', [])])
            steps.append(f'{{ {credit}, {packets} }}')
        items.append(f'{{ {string(c["name"])}, {c["packet_size"]}, {c["window"]}, {queue}, '
                     f'{tables.array("struct vector_step", steps)}, {close_of(c["close"])} }}')
    tables.add('vector_sends', 'vector_send', items)


def message_tables(tables, types, made):
    items = []
    for m in made['messages']:
        header = ', '.join(str(v) for v in (int(jcp.Kind[m['kind']]), int(jcp.Status[m['status']]),
                                            m['service'], m['method'], m['id']))
        items.append(f'{{ {string(m["name"])}, {{ {header} }}, {tables.octets(m["hex"])}, '
                     f'{{ {payload(tables, types, m["type"], m["payload"])} }} }}')
    tables.add('vector_messages', 'vector_whole', items)
    items = []
    for o in made['odd_payloads']:
        value = payload(tables, types, o['type'], o['payload'])
        items.append(f'{{ {string(o["name"])}, jcp_{o["type"]}_fields, {tables.octets(o["hex"])}, '
                     f'{{ {value} }} }}')
    tables.add('vector_odds', 'vector_odd', items)


def feature_tables(tables, made):
    tables.add('vector_features', 'vector_feature',
               [f'{{ COMPANION_FEATURE_{f["name"].upper()}, {f["service"]}, {f["version"]}, '
                f'{f["features"]}u }}' for f in made['features']])
    items = []
    for h in made['hellos']:
        features = ' | '.join(f'1u << COMPANION_FEATURE_{f.upper()}' for f in h['features'])
        items.append(f'{{ {string(h["name"])}, {tables.octets(h["hex"])}, {features or 0}, '
                     f'jcp_{h["payload"].get("phone", {}).get("platform", "PLATFORM_UNSPECIFIED")} }}')
    tables.add('vector_hellos', 'vector_hello', items)


def main():
    out = pathlib.Path(sys.argv[1])
    types = vectors.schemas()
    tables = Tables()
    packet_tables(tables, json.loads((vectors.OUT / 'packets.json').read_text()))
    message_tables(tables, types, json.loads((vectors.OUT / 'messages.json').read_text()))
    feature_tables(tables, json.loads((vectors.OUT / 'features.json').read_text()))
    out.write_text('/* Made by tests/companion/gen_vectors.py */\n#include "vectors.h"\n\n' +
                   '\n'.join(tables.lines) + '\n')


if __name__ == '__main__':
    main()
