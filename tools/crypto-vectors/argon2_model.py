#!/usr/bin/env python3
"""Argon2id (RFC 9106) written a second time, slowly and as the RFC says it, over Python's own
BLAKE2b (hashlib), to check libraries/security/crypto/src/argon2.cpp against. It first computes
the RFC's own test vector and stops when that is wrong.

    tools/crypto-vectors/argon2_model.py > libraries/security/crypto/tests/vectors/argon2id.rsp

writes known answers of the reference implementation, computed here again, and a grid of small
costs: lanes, passes, memory that is no multiple of 4 * lanes, segments of more than 128 blocks,
and results shorter and longer than 64 bytes. It takes about a minute.
"""
import hashlib
import struct
import sys

M64 = (1 << 64) - 1


def le32(value):
    return struct.pack('<I', value)


def blake(size, data):
    return hashlib.blake2b(data, digest_size=size).digest()


def long_hash(size, data):  # H', 3.3
    if size <= 64:
        return blake(size, le32(size) + data)
    r = -(-size // 32) - 2
    v = [blake(64, le32(size) + data)]
    while len(v) < r:
        v.append(blake(64, v[-1]))
    return b''.join(x[:32] for x in v) + blake(size - 32 * r, v[-1])


def gb(v, a, b, c, d):  # 3.6
    for one, two in ((32, 24), (16, 63)):
        v[a] = (v[a] + v[b] + 2 * (v[a] & 0xffffffff) * (v[b] & 0xffffffff)) & M64
        x = v[d] ^ v[a]
        v[d] = (x >> one | x << (64 - one)) & M64
        v[c] = (v[c] + v[d] + 2 * (v[c] & 0xffffffff) * (v[d] & 0xffffffff)) & M64
        x = v[b] ^ v[c]
        v[b] = (x >> two | x << (64 - two)) & M64


def permute(words, places):
    v = [words[p] for p in places]
    for a, b, c, d in ((0, 4, 8, 12), (1, 5, 9, 13), (2, 6, 10, 14), (3, 7, 11, 15),
                       (0, 5, 10, 15), (1, 6, 11, 12), (2, 7, 8, 13), (3, 4, 9, 14)):
        gb(v, a, b, c, d)
    for p, x in zip(places, v):
        words[p] = x


def compress(x, y):  # G, 3.5
    r = [a ^ b for a, b in zip(x, y)]
    z = list(r)
    for row in range(8):
        permute(z, [16 * row + i for i in range(16)])
    for column in range(8):
        permute(z, [16 * i + 2 * column + j for i in range(8) for j in (0, 1)])
    return [a ^ b for a, b in zip(z, r)]


def argon2id(password, salt, t, m, p, size, secret=b'', extra=b''):
    h0 = blake(64, b''.join(map(le32, (p, size, m, t, 0x13, 2))) + b''.join(
        le32(len(part)) + part for part in (password, salt, secret, extra)))
    m1 = 4 * p * (m // (4 * p))
    q = m1 // p
    seg = q // 4
    lanes = [[None] * q for _ in range(p)]
    for i in range(p):
        for j in (0, 1):
            lanes[i][j] = list(struct.unpack('<128Q', long_hash(1024, h0 + le32(j) + le32(i))))
    zero = [0] * 128
    for r in range(t):
        for sl in range(4):
            done = [list(lane) for lane in lanes]  # what other lanes may refer to
            for i in range(p):
                chosen = []
                if r == 0 and sl < 2:
                    for counter in range(1, -(-seg // 128) + 1):
                        z = [r, i, sl, m1, t, 2, counter] + [0] * 121
                        chosen += compress(zero, compress(zero, z))
                for n in range(seg):
                    j = sl * seg + n
                    if r == 0 and j < 2:
                        continue
                    before = lanes[i][(j - 1) % q]
                    pair = chosen[n] if chosen else before[0]
                    j1, j2 = pair & 0xffffffff, pair >> 32
                    lane = i if r == 0 and sl == 0 else j2 % p
                    # W as a list of columns, oldest first, as 3.4.2 describes it.
                    if r == 0:
                        window = list(range(sl * seg))
                    else:
                        window = [c % q for c in range((sl + 1) * seg, (sl + 4) * seg)]
                    if lane == i:
                        window += range(sl * seg, j)
                        window.pop()  # B[i][j-1]
                    elif n == 0:
                        window.pop()
                    x = j1 * j1 >> 32
                    column = window[len(window) - 1 - (len(window) * x >> 32)]
                    source = lanes if lane == i else done
                    new = compress(before, source[lane][column])
                    if r > 0:
                        new = [a ^ b for a, b in zip(new, lanes[i][j])]
                    lanes[i][j] = new
    c = zero
    for lane in lanes:
        c = [a ^ b for a, b in zip(c, lane[-1])]
    return long_hash(size, struct.pack('<128Q', *c))


# The reference implementation's own known answers (src/test.c at phc-winner-argon2, Apache-2.0
# or CC0), all with "somesalt": what an independent program computed.
REFERENCE = [
    (2, 256, 1, '9dfeb910e80bad0311fee20f9c0e2b12c17987b4cac90c2ef54d5b3021c68bfe'),
    (2, 256, 2, '6d093c501fd5999645e0ea3bf620d7b8be7fd2db59c20d9fff9539da2bf57037'),
]
REFERENCE_LARGE = [  # too much for this model
    (1, 65536, 1, 'f6a5adc1ba723dddef9b5ac1d464e180fcd9dffc9d1cbf76cca2fed795d9ca98'),
    (2, 65536, 1, '09316115d5cf24ed5a15a31a3ba326e5cf32edc24702987c02b6566f61913cf7'),
]


def show(password, salt, t, m, p, tag, secret=b'', extra=b''):
    print()
    for name, value in (('password', password.hex()), ('salt', salt.hex()), ('passes', t),
                        ('memory', m), ('lanes', p), ('secret', secret.hex()),
                        ('extra', extra.hex()), ('tag', tag.hex())):
        print(f'{name} = {value}'.rstrip())


def main():
    rfc = (b'\1' * 32, b'\2' * 16, 3, 32, 4)
    more = {'secret': b'\3' * 8, 'extra': b'\4' * 12}
    tag = argon2id(*rfc, 32, **more)
    if tag.hex() != '0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659':
        sys.exit('the model does not give the tag of RFC 9106 5.3')
    print('# Written by tools/crypto-vectors/argon2_model.py, which says where each part is from.')
    print('[source = RFC 9106 5.3]')
    show(*rfc, tag, **more)
    print('\n[source = reference implementation]')
    for t, m, p, known in REFERENCE:
        if argon2id(b'password', b'somesalt', t, m, p, 32).hex() != known:
            sys.exit('the model does not agree with the reference implementation')
        show(b'password', b'somesalt', t, m, p, bytes.fromhex(known))
    for t, m, p, known in REFERENCE_LARGE:
        show(b'password', b'somesalt', t, m, p, bytes.fromhex(known))
    print('\n[source = model]')
    grid = [(1, 8, 1, 32), (1, 11, 1, 4), (2, 15, 1, 64), (3, 16, 2, 65), (1, 31, 3, 96),
            (2, 47, 5, 33), (4, 57, 7, 100), (1, 515, 1, 32), (2, 1029, 2, 128), (1, 1100, 1, 16)]
    for number, (t, m, p, size) in enumerate(grid):
        password, salt = bytes(range(number * 5)), bytes(range(100, 108 + number))
        show(password, salt, t, m, p, argon2id(password, salt, t, m, p, size))


if __name__ == '__main__':
    main()
