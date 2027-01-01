#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 tools/link/vectors.py [--check]
#
# Makes dfu/vectors/session.json, the vectors shared by everybody who speaks the link's session
# (docs/architecture/link-session.md), with the reference implementation (session.py). With --check
# nothing is written, and a file that differs is an error. dfu/vectors/README.md describes the
# format. Every key and nonce in it is made from its name, and none is used anywhere else.

import argparse
import hashlib
import json
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
OUT = ROOT / 'dfu/vectors/session.json'
sys.path.insert(0, str(HERE))

import session as s  # noqa: E402

REBOOT, REBOOT_RSP = 0x8e, 0x8f


def made(name, size=32):
    """Bytes of our own making, the same at every run."""
    return hashlib.sha256(b'janus link vectors: ' + name.encode()).digest()[:size]


def exchange(name, who=s.WHO_PAGE, tail=''):
    """All values of one pairing. tail makes another watch's nonce."""
    a, b = made(name + ' client'), made(name + ' watch')
    na = made(name + ' client nonce', 16)
    nb = made(name + ' watch nonce' + tail, 16)
    pair = bytes((s.VERSION, who)) + s.public_key(a)
    public = s.public_key(b)
    secret = s.shared_secret(a, public)
    assert secret == s.shared_secret(b, pair[2:])
    t = s.transcript(pair, public, na, nb)
    key = s.session_key(secret, t)
    return dict(client_private=a, watch_private=b, pair=pair, watch_public=public, client_nonce=na,
                watch_nonce=nb, secret=secret, commitment=s.commitment(pair, public, nb),
                transcript=t, number=s.number(t), key=key)


def derived(key, na, nb):
    to_watch, to_client = s.direction_keys(key, na, nb)
    return dict(id=s.key_id(key), proof=s.proof(key, na, nb), to_watch=to_watch,
                to_client=to_client)


def pairings():
    out = []
    for name, who in (('a web page', s.WHO_PAGE), ('an app', s.WHO_APP)):
        e = exchange(name, who)
        out.append(dict(name=name, who=who, **e,
                        **derived(e['key'], e['client_nonce'], e['watch_nonce'])))
    # The first of these whose number begins with zeros
    n = 0
    while int(exchange('a small number', tail=f' {n}')['number']) >= 1000:
        n += 1
    e = exchange('a small number', tail=f' {n}')
    out.append(dict(name='a small number', who=s.WHO_PAGE, **e,
                    **derived(e['key'], e['client_nonce'], e['watch_nonce'])))
    return out


def resumptions():
    out = []
    for name in ('one connection', 'the next one with the same key'):
        key, na, nb = made('a kept key'), made(name + ' client', 16), made(name + ' watch', 16)
        out.append(dict(name=name, key=key, client_nonce=na, watch_nonce=nb,
                        **derived(key, na, nb)))
    return out


def body(size):
    """A body that counts up, so that a lost byte shows."""
    return bytes(i & 0xff for i in range(size))


def sealings():
    out = []
    for name, sequence, m, mtu in (
            ('no body, the first', 1, s.message(s.DEVICE_INFO), 244),
            ('a block of sixteen exactly', 2, s.message(REBOOT, body(12)), 244),
            ('fills one frame exactly', 3, s.message(0x92, body(244 - 4 - 24 - 4)), 244),
            ('one byte too many for one frame', 4, s.message(0x92, body(244 - 4 - 24 - 3)), 244),
            ('frames of 20', 300, s.message(REBOOT_RSP, body(40)), 20),
            ('a number of more than 32 bits', 0x0102030405, s.message(REBOOT, b'\0'), 244),
            ('the longest message', 7, s.message(0x83, body(s.MESSAGE_MAX - 4)), 244)):
        key = made('sealing')
        sealed = s.Sender(key).seal(m, sequence)
        out.append(dict(name=name, key=key, sequence=sequence, message=m, sealed=sealed, mtu=mtu,
                        frames=s.frames(sealed, mtu, s.SEALED)))
    return out


def flipped(b, at, bit=0):
    return b[:at] + bytes((b[at] ^ 1 << bit,)) + b[at + 1:]


def receipts():
    """Sealed messages one after the other at one receiver, and which of them it takes."""
    key, other = made('received'), made('received the other way')

    def sealed(n, m=None, k=key):
        return s.Sender(k).seal(s.message(REBOOT, bytes((n & 0xff,))) if m is None else m, n)

    cases = [
        ('one after the other', [sealed(1), sealed(2), sealed(3)]),
        ('a gap', [sealed(1), sealed(5), sealed(6)]),
        ('the same again', [sealed(1), sealed(1), sealed(2)]),
        ('out of order', [sealed(2), sealed(1), sealed(3)]),
        ('number 0', [sealed(0), sealed(1)]),
        ('a bit of the number flipped', [flipped(sealed(1), 0, 1), sealed(1)]),
        ('a high bit of the number flipped', [flipped(sealed(1), 7, 7), sealed(1)]),
        ('a bit of the text flipped', [flipped(sealed(1), 8), sealed(1)]),
        ('a bit of the tag flipped', [flipped(sealed(1), -1 + len(sealed(1)), 7), sealed(1)]),
        ('the tag cut short', [sealed(1)[:-1], sealed(1)]),
        ('nothing but a number and a tag', [sealed(1, b''), sealed(2)]),
        ('a message shorter than its head', [sealed(1, b'\x8e\0\0'), sealed(2)]),
        ('empty', [b'', sealed(1)]),
        ('sealed for the other direction', [sealed(1, k=other), sealed(1)]),
        ('seven refused, then a good one', [sealed(1, k=other)] * 7 + [sealed(1)]),
        ('eight refused end the connection', [sealed(1, k=other)] * 8),
        ('eight refused, but not in a row',
         [sealed(1, k=other)] * 7 + [sealed(1)] + [sealed(1)] * 7 + [sealed(2)]),
    ]
    out = []
    for name, messages in cases:
        r, taken = s.Receiver(key), []
        for m in messages:
            try:
                taken.append(r.open(m))
            except s.Refused:
                taken.append(None)
        out.append(dict(name=name, key=key, sealed=messages, taken=taken, ends=r.failed >= 8))
    return out


def reassemblies():
    """Frames one after the other, and what comes together of them."""
    m, n = s.message(REBOOT, body(30)), s.message(s.DEVICE_INFO)
    sealed = s.Sender(made('received')).seal(m)
    plain, secret = s.frames(m, 20), s.frames(sealed, 20, s.SEALED)
    recolored = bytes((s.SEALED,)) + plain[1][1:]
    middle = bytes((s.PLAIN, s.MIDDLE)) + plain[1][2:]
    cases = [
        ('a plain one and a sealed one', plain + secret),
        ('a later frame of the other category', [plain[0], recolored, *plain[1:]]),
        ('a whole one in the middle', [secret[0], *s.frames(n, 20), *secret[1:]]),
        ('a first one starts over', [plain[0], *secret]),
        ('a middle one lost', [secret[0], *secret[2:]]),
        ('a last one with nothing before it', [secret[-1]]),
        ('more than the length says', [plain[0], middle, plain[1]]),
        ('bytes past a whole one', [s.frames(n, 20)[0] + b'\xff']),
        ('a whole one cut short', [s.frames(n, 20)[0][:-1]]),
        ('another category', [b'\x03' + s.frames(n, 20)[0][1:]]),
        ('longer than any message', [struct.pack('<BBH', s.SEALED, s.FIRST, s.MESSAGE_MAX + 25)
                                     + bytes(16)]),
    ]
    out = []
    for name, frames in cases:
        r = s.Reassembler()
        got = [r.push(f) for f in frames]
        out.append(dict(name=name, frames=frames, whole=[
            None if g is None else dict(category=g[0], bytes=g[1]) for g in got]))
    return out


def keys_refused():
    good = s.public_key(made('a good key'))
    y = int.from_bytes(good[33:], 'big')
    return [dict(name=name, public=public) for name, public in (
        ('not on the curve', flipped(good, 64)),
        ('all zeros', b'\x04' + bytes(64)),
        ('X not below the prime', b'\x04' + b'\xff' * 32 + good[33:]),
        ('Y not below the prime', good[:33] + b'\xff' * 32),
        ('compressed', bytes((2 + (y & 1),)) + good[1:33]),
        ('compressed, filled up', bytes((2 + (y & 1),)) + good[1:]),
        ('the point at infinity', bytes(65)),
        ('a byte short', good[:-1]),
    )]


def info_body(flags):
    """DEVICE_INFO_RSP of a JanusOS "test" on an HK10 Pro Max, all else unknown."""
    version = b'JanusOS test'
    b = struct.pack('<HH', s.OK, 7) + b'hk10promax'.ljust(24, b'\0') + version.ljust(32, b'\0')
    b += bytes(1 + 8) + b'\x01' + bytes(2 + 260 + 16) + bytes((flags,))
    return (b + version.ljust(48, b'\0')).ljust(1010, b'\0')


class Talk:
    """A connection written down: who sends which frames, and what the watch's user does."""

    def __init__(self, name, key, mtu, client, watch):
        self.steps, self.mtu, self.last = [], mtu, 0
        self.out = dict(name=name, mtu=mtu, key=key, client_random=client, watch_random=watch,
                        steps=self.steps)
        self.keys = None

    def begin(self, key, na, nb):
        to_watch, to_client = s.direction_keys(key, na, nb)
        self.keys = {'client': s.Sender(to_watch), 'watch': s.Sender(to_client)}

    def say(self, who, m, sealed=False):
        step = {'from': who, 'sealed': sealed, 'message': m}
        if sealed:
            step['frames'] = s.frames(self.keys[who].seal(m), self.mtu, s.SEALED)
        else:
            step['frames'] = s.frames(m, self.mtu)
        self.steps.append(step)

    def user(self, does):
        self.steps.append({'user': does})


def head(result, more=b''):
    return struct.pack('<H', result) + more


def ask(talk, e):
    talk.say('client', s.message(s.PAIR, e['pair']))
    talk.say('watch', s.message(s.PAIR_REPLY, struct.pack('<HBBH', s.OK, s.VERSION, 0, 0) +
                                e['watch_public'] + e['commitment']))
    talk.say('client', s.message(s.PAIR_NONCE, e['client_nonce']))
    talk.say('watch', s.message(s.PAIR_NUMBER, struct.pack('<HH', s.OK, 29) + e['watch_nonce']))
    talk.begin(e['key'], e['client_nonce'], e['watch_nonce'])


def connections():
    info, answer = s.message(s.DEVICE_INFO), s.message(s.DEVICE_INFO_RSP, info_body(s.INFO_SESSION))
    reboot = s.message(REBOOT, b'\0')
    out = []
    for name, mtu, does in (('allowed', 244, 'allows'), ('allowed, frames of 20', 20, 'allows'),
                            ('refused', 244, 'refuses'), ('nobody answers', 244, 'does nothing')):
        e = exchange('connection')
        t = Talk(name, None, mtu, [e['client_private'], e['client_nonce']],
                 [e['watch_private'], e['watch_nonce']])
        t.say('client', info)
        t.say('watch', answer)
        t.say('client', reboot)
        t.say('watch', s.message(REBOOT_RSP, head(s.NOT_TRUSTED)))
        ask(t, e)
        t.user(does)
        if does != 'allows':
            t.say('watch', s.message(s.SESSION, struct.pack(
                '<HH', s.REFUSED if does == 'refuses' else s.NOBODY, 0)), True)
            out.append(t.out)
            continue
        t.say('watch', s.message(s.SESSION, struct.pack('<HH', s.OK, 600)), True)
        t.say('client', info, True)
        t.say('watch', answer, True)
        t.say('client', reboot, True)
        t.say('watch', s.message(REBOOT_RSP, head(s.OK)), True)
        out.append(t.out)

    e = exchange('connection')
    key, na, nb = e['key'], made('resumed client', 16), made('resumed watch', 16)
    t = Talk('resumed with the key of "allowed"', key, 244, [na], [nb])
    t.say('client', s.message(s.RESUME, bytes((s.VERSION,)) + s.key_id(key) + na))
    t.say('watch', s.message(s.RESUME_REPLY, struct.pack('<HBB', s.OK, s.VERSION, 0) + nb +
                             s.proof(key, na, nb)))
    t.begin(key, na, nb)
    t.say('client', info, True)
    t.say('watch', answer, True)
    out.append(t.out)

    unknown = made('a key the watch does not have')
    t = Talk('a key the watch does not have', unknown, 244, [na], [])
    t.say('client', s.message(s.RESUME, bytes((s.VERSION,)) + s.key_id(unknown) + na))
    t.say('watch', s.message(s.RESUME_REPLY, struct.pack('<HBB', s.NOT_TRUSTED, s.VERSION, 0)))
    out.append(t.out)
    return out


def answers_refused():
    """What a client must not go on from: a watch's answers that do not add up."""
    e = exchange('connection')
    key, na, nb = made('a kept key'), made('resumed client', 16), made('resumed watch', 16)
    reply = struct.pack('<HBBH', s.OK, s.VERSION, 0, 0)

    def pair(name, public, committed, nonce):
        return dict(name=name, client_random=[e['client_private'], e['client_nonce']],
                    pair_reply=reply + public + committed,
                    pair_number=struct.pack('<HH', s.OK, 29) + nonce)

    good = e['watch_public'], e['commitment'], e['watch_nonce']
    out = dict(pair=[
        pair('another nonce than committed to', good[0], good[1], flipped(good[2], 15)),
        pair('a bit of the commitment flipped', good[0], flipped(good[1], 0), good[2]),
        pair('committed to for another key', good[0], s.commitment(
            e['pair'], s.public_key(made('another watch')), good[2]), good[2])], resume=[])
    ok = struct.pack('<HBB', s.OK, s.VERSION, 0)
    for name, proved in (('a bit of the proof flipped', flipped(s.proof(key, na, nb), 31)),
                         ('proved with another key', s.proof(made('another key'), na, nb)),
                         ('proved for another connection',
                          s.proof(key, made('another client', 16), nb))):
        out['resume'].append(dict(name=name, key=key, client_random=[na],
                                  resume_reply=ok + nb + proved))
    return out


def plain(v):
    """Bytes as hexadecimal, all the way down."""
    if isinstance(v, bytes):
        return v.hex()
    if isinstance(v, dict):
        return {k: plain(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [plain(x) for x in v]
    return v


def main():
    parser = argparse.ArgumentParser(description='Make dfu/vectors/session.json.')
    parser.add_argument('--check', action='store_true', help='only compare')
    a = parser.parse_args()
    text = json.dumps(plain(dict(
        pair=pairings(), resume=resumptions(), seal=sealings(), receive=receipts(),
        frames=reassemblies(), keys_refused=keys_refused(), answers_refused=answers_refused(),
        connections=connections())), indent=1) + '\n'
    if not a.check:
        OUT.parent.mkdir(exist_ok=True)
        OUT.write_text(text, encoding='utf-8')
    elif not OUT.exists() or OUT.read_text(encoding='utf-8') != text:
        sys.exit(f'{OUT.relative_to(ROOT)}: differs from what tools/link/vectors.py makes')


if __name__ == '__main__':
    main()
