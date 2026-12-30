#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A small reference implementation of the link's session (docs/architecture/link-session.md): the
# keys, the number, the frames and the sealed messages, and the client's side of a connection,
# without any transport. tools/link/vectors.py makes the shared vectors with it, and the tests that
# play a client against the firmware in QEMU use it.
#
# The cryptography is written out here, on the standard library alone, to be read and compared. It
# is slow, and its time depends on the keys: for tests only, never for a key that protects a watch.

import hashlib
import hmac
import secrets
import struct

VERSION = 1
WHO_PAGE, WHO_APP = 1, 2
PLAIN, SEALED = 1, 2
WHOLE, FIRST, MIDDLE, LAST = range(4)

DEVICE_INFO, DEVICE_INFO_RSP = 0x88, 0x89
PAIR, PAIR_REPLY, PAIR_NONCE, PAIR_NUMBER = 0x99, 0x9a, 0x9b, 0x9c
SESSION, RESUME, RESUME_REPLY = 0x9d, 0x9e, 0x9f

OK, INVALID, NOT_READY, REFUSED = 0, 2, 4, 11
NOT_TRUSTED, NOBODY = 0x80, 0x81

# In DEVICE_INFO_RSP's flags, the byte at INFO_FLAGS of its body
INFO_FLAGS = 348
INFO_SESSION, INFO_MOVES = 0x04, 0x08

# Bytes of a message at most, and what sealing adds
MESSAGE_MAX = 4372
SEAL = 24


class Refused(Exception):
    """What came must not be taken."""


# ---- P-256 (FIPS 186-5, SEC 1)

P = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffff
N = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
B = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b
G = (0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296,
     0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5)


def _add(a, b):
    if a is None or b is None:
        return b if a is None else a
    if a[0] == b[0]:
        if (a[1] + b[1]) % P == 0:
            return None
        slope = (3 * a[0] * a[0] - 3) * pow(2 * a[1], -1, P)
    else:
        slope = (b[1] - a[1]) * pow(b[0] - a[0], -1, P)
    x = (slope * slope - a[0] - b[0]) % P
    return x, (slope * (a[0] - x) - a[1]) % P


def _multiply(k, point):
    result = None
    while k:
        if k & 1:
            result = _add(result, point)
        point = _add(point, point)
        k >>= 1
    return result


def public_key(private):
    """The 65 bytes 04 | X | Y of a private key of 32 bytes, big-endian."""
    k = int.from_bytes(private, 'big')
    if not 0 < k < N:
        raise Refused('no private key of P-256')
    x, y = _multiply(k, G)
    return b'\x04' + x.to_bytes(32, 'big') + y.to_bytes(32, 'big')


def shared_secret(private, public):
    """ECDH: the shared point's X, 32 bytes, big-endian. The other side's key is checked first."""
    if len(public) != 65 or public[0] != 4:
        raise Refused('not an uncompressed point')
    x, y = int.from_bytes(public[1:33], 'big'), int.from_bytes(public[33:], 'big')
    if x >= P or y >= P or (y * y - (x * x * x - 3 * x + B)) % P != 0:
        raise Refused('not a point of the curve')
    return _multiply(int.from_bytes(private, 'big'), (x, y))[0].to_bytes(32, 'big')


# ---- AES-256-GCM (FIPS 197, NIST SP 800-38D), with nonces of 12 bytes and tags of 16

def _tables():
    p = q = 1
    box = [0x63] * 256
    while True:
        p ^= (p << 1) ^ (0x11b if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xff
        q ^= 0x09 if q & 0x80 else 0
        rotated = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4)
        box[p] = (rotated ^ 0x63) & 0xff
        if p == 1:
            return bytes(box)


SBOX = _tables()
TWICE = bytes((i << 1 ^ (0x1b if i & 0x80 else 0)) & 0xff for i in range(256))


def _schedule(key):
    words = [key[i:i + 4] for i in range(0, 32, 4)]
    constant = 1
    for i in range(8, 60):
        w = words[-1]
        if i % 8 == 0:
            w = bytes(SBOX[b] for b in w[1:] + w[:1])
            w = bytes((w[0] ^ constant,)) + w[1:]
            constant = TWICE[constant]
        elif i % 8 == 4:
            w = bytes(SBOX[b] for b in w)
        words.append(bytes(a ^ b for a, b in zip(words[-8], w)))
    return [b''.join(words[i:i + 4]) for i in range(0, 60, 4)]


def _block(rounds, block):
    s = bytes(a ^ b for a, b in zip(block, rounds[0]))
    for n, key in enumerate(rounds[1:], 1):
        s = bytes(SBOX[s[(i + 4 * (i % 4)) % 16]] for i in range(16))
        if n < 14:
            mixed = bytearray()
            for c in range(0, 16, 4):
                a = s[c:c + 4]
                for i in range(4):
                    b, d = a[i], a[(i + 1) % 4]
                    mixed.append(TWICE[b ^ d] ^ d ^ a[(i + 2) % 4] ^ a[(i + 3) % 4])
            s = bytes(mixed)
        s = bytes(a ^ b for a, b in zip(s, key))
    return s


def _gcm(key, nonce, data, encrypt):
    rounds = _schedule(key)
    h = int.from_bytes(_block(rounds, bytes(16)), 'big')

    def times_h(x):
        product, v = 0, h
        for i in range(127, -1, -1):
            if x >> i & 1:
                product ^= v
            v = v >> 1 ^ (0xe1 << 120 if v & 1 else 0)
        return product

    out = bytearray()
    for i in range(0, len(data), 16):
        stream = _block(rounds, nonce + (i // 16 + 2).to_bytes(4, 'big'))
        out += bytes(a ^ b for a, b in zip(data[i:i + 16], stream))
    ciphertext = bytes(out) if encrypt else data
    y = 0
    for i in range(0, len(ciphertext), 16):
        y = times_h(y ^ int.from_bytes(ciphertext[i:i + 16].ljust(16, b'\0'), 'big'))
    y = times_h(y ^ len(ciphertext) * 8)
    first = _block(rounds, nonce + (1).to_bytes(4, 'big'))
    return bytes(out), (y ^ int.from_bytes(first, 'big')).to_bytes(16, 'big')


# ---- the keys

def sha256(*parts):
    return hashlib.sha256(b''.join(parts)).digest()


def mac(key, *parts):
    return hmac.new(key, b''.join(parts), hashlib.sha256).digest()


def hkdf(secret, salt, info):
    """HKDF-SHA256 (RFC 5869) for 32 bytes, which are the first block."""
    return mac(mac(salt, secret), info, b'\x01')


def commitment(pair, watch_public, watch_nonce):
    return sha256(b'commit', pair[:67], watch_public, watch_nonce)


def transcript(pair, watch_public, client_nonce, watch_nonce):
    return sha256(b'janus link 1', pair[:67], watch_public, client_nonce, watch_nonce)


def number(t):
    """The six digits on both screens, as text."""
    return '%06d' % (struct.unpack('<I', sha256(b'number', t)[:4])[0] % 1000000)


def session_key(secret, t):
    return hkdf(secret, t, b'janus link 1 key')


def key_id(key):
    return mac(key, b'id')[:8]


def proof(key, client_nonce, watch_nonce):
    return mac(key, b'proof', client_nonce, watch_nonce)


def direction_keys(key, client_nonce, watch_nonce):
    """The key of what the client sends, and of what the watch sends."""
    return (mac(key, b'to watch', client_nonce, watch_nonce),
            mac(key, b'to client', client_nonce, watch_nonce))


# ---- messages, sealed messages and frames

def message(ident, body=b''):
    return struct.pack('<HH', ident, len(body)) + body


def parse(m):
    if len(m) < 4 or len(m) < 4 + struct.unpack_from('<H', m, 2)[0]:
        raise Refused('a message cut short')
    ident, length = struct.unpack_from('<HH', m)
    return ident, m[4:4 + length]


class Sender:
    """One direction's sending end."""

    def __init__(self, key):
        self.key, self.sequence = key, 0

    def seal(self, m, sequence=None):
        self.sequence = self.sequence + 1 if sequence is None else sequence
        counted = struct.pack('<Q', self.sequence)
        return counted + b''.join(_gcm(self.key, bytes(4) + counted, m, True))


class Receiver:
    """One direction's receiving end. After eight in a row not taken the connection is to end."""

    def __init__(self, key):
        self.key, self.last, self.failed = key, 0, 0

    def open(self, sealed):
        try:
            if len(sealed) < SEAL + 4:
                raise Refused('too short')
            counted, ciphertext, tag = sealed[:8], sealed[8:-16], sealed[-16:]
            sequence = struct.unpack('<Q', counted)[0]
            if sequence <= self.last:
                raise Refused('a number not above the last one taken')
            m, right = _gcm(self.key, bytes(4) + counted, ciphertext, False)
            if not hmac.compare_digest(tag, right):
                raise Refused('the tag does not match')
        except Refused:
            self.failed += 1
            raise
        self.last, self.failed = sequence, 0
        return m


def frames(m, mtu, category=PLAIN):
    """A message, or a sealed one, in writes or notifications of up to mtu bytes."""
    if len(m) + 4 <= mtu:
        return [struct.pack('<BBH', category, WHOLE, len(m)) + m]
    out, at = [struct.pack('<BBH', category, FIRST, len(m)) + m[:mtu - 4]], mtu - 4
    while at < len(m):
        n = min(len(m) - at, mtu - 2)
        out.append(bytes((category, LAST if at + n == len(m) else MIDDLE)) + m[at:at + n])
        at += n
    return out


class Reassembler:
    """Frames put together again: push() gives (category, bytes), or None."""

    def __init__(self):
        self.have, self.want, self.category = None, 0, 0

    def push(self, f):
        if len(f) < 2 or f[0] not in (PLAIN, SEALED) or f[1] > LAST:
            return None
        category, flag = f[0], f[1]
        if flag in (WHOLE, FIRST):
            self.have = None
            if len(f) < 4:
                return None
            length, body = struct.unpack_from('<H', f, 2)[0], f[4:]
            if flag == WHOLE:
                return (category, body[:length]) if len(body) >= length else None
            if length > MESSAGE_MAX + (SEAL if category == SEALED else 0) or len(body) > length:
                return None
            self.have, self.want, self.category = body, length, category
            return None
        if self.have is None or category != self.category or \
                len(self.have) + len(f) - 2 > self.want:
            self.have = None
            return None
        self.have += f[2:]
        if flag == MIDDLE:
            return None
        whole, self.have = self.have, None
        return (category, whole) if len(whole) == self.want else None


# ---- the client's side of a connection

class Client:
    """
    The client's steps, each giving the message to send and taking the watch's. The key is K once
    there is one, to be kept for a later connection.
    """

    def __init__(self, key=None, who=WHO_PAGE, random=secrets.token_bytes):
        self.key, self.who, self.random = key, who, random
        self.sender = self.receiver = None

    def _derive(self, watch_nonce):
        to_watch, to_client = direction_keys(self.key, self.nonce, watch_nonce)
        self.sender, self.receiver = Sender(to_watch), Receiver(to_client)

    def pair(self):
        self.private = self.random(32)
        self.pair_body = bytes((VERSION, self.who)) + public_key(self.private)
        return message(PAIR, self.pair_body)

    def pair_reply(self, body):
        """The watch's key: gives PAIR_NONCE."""
        result = struct.unpack_from('<H', body)[0]
        if result != OK:
            raise Refused(f'PAIR: {result}, {struct.unpack_from("<H", body, 4)[0]} s to wait')
        self.watch_public, self.committed = body[6:71], body[71:103]
        self.secret = shared_secret(self.private, self.watch_public)
        self.nonce = self.random(16)
        return message(PAIR_NONCE, self.nonce)

    def pair_number(self, body):
        """The watch's nonce: gives the number to show."""
        result = struct.unpack_from('<H', body)[0]
        if result != OK:
            raise Refused(f'PAIR_NONCE: {result}')
        watch_nonce = body[4:20]
        if not hmac.compare_digest(
                self.committed, commitment(self.pair_body, self.watch_public, watch_nonce)):
            raise Refused('the watch\'s commitment does not match')
        t = transcript(self.pair_body, self.watch_public, self.nonce, watch_nonce)
        self.key = session_key(self.secret, t)
        self._derive(watch_nonce)
        return number(t)

    def session(self, sealed):
        """The user's answer: gives the seconds the watch keeps the key without a connection."""
        ident, body = parse(self.receiver.open(sealed))
        if ident != SESSION:
            raise Refused(f'message {ident:#x} in place of SESSION')
        result, keep = struct.unpack_from('<HH', body)
        if result != OK:
            self.key = None
            raise Refused(f'SESSION: {result}')
        return keep

    def resume(self):
        self.nonce = self.random(16)
        return message(RESUME, bytes((VERSION,)) + key_id(self.key) + self.nonce)

    def resume_reply(self, body):
        result = struct.unpack_from('<H', body)[0]
        if result != OK:
            raise Refused(f'RESUME: {result}')
        watch_nonce = body[4:20]
        if not hmac.compare_digest(body[20:52], proof(self.key, self.nonce, watch_nonce)):
            raise Refused('the watch does not have the key')
        self._derive(watch_nonce)
