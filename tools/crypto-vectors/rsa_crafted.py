"""Crafted RSA cases for the key-limit tests (deterministic, Python integers only).

Each case is a signature that verifies except for the check under test:
- e = 2 over a 2048-bit prime modulus p (s = sqrt(EM) mod p);
- a 2047-bit prime modulus with e = 3 (s = EM^(1/3) mod p);
- PSS over a 2049-bit prime modulus (emLen = k - 1) whose k-byte value is 0x01 || EM,
  and its control, 0x00 || EM.

    python3 tools/crypto-vectors/rsa_crafted.py > libraries/security/crypto/tests/vectors/rsa_crafted.rsp

A few minutes of pure-Python prime search; the seed is fixed, so the output is too.
"""
import hashlib
import random

rng = random.Random(20261211)


def is_prime(n):
    if n < 2:
        return False
    for q in (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37):
        if n % q == 0:
            return n == q
    d, r = n - 1, 0
    while d % 2 == 0:
        d //= 2
        r += 1
    for _ in range(40):
        a = rng.randrange(2, n - 1)
        x = pow(a, d, n)
        if x in (1, n - 1):
            continue
        for _ in range(r - 1):
            x = x * x % n
            if x == n - 1:
                break
        else:
            return False
    return True


def prime(bits, top=None, cond=lambda p: True):
    while True:
        p = rng.getrandbits(bits) | (1 << (bits - 1)) | 1
        if top is not None:
            p |= top
        if cond(p) and is_prime(p):
            return p


SHA256_INFO = bytes.fromhex('3031300d060960864801650304020105000420')


def pkcs1(msg, k):
    t = SHA256_INFO + hashlib.sha256(msg).digest()
    return int.from_bytes(b'\x00\x01' + b'\xff' * (k - len(t) - 3) + b'\x00' + t, 'big')


def mgf1(seed, n):
    out = b''
    c = 0
    while len(out) < n:
        out += hashlib.sha256(seed + c.to_bytes(4, 'big')).digest()
        c += 1
    return out[:n]


def pss(msg, em_bits, salt):
    em_len = (em_bits + 7) // 8
    mh = hashlib.sha256(msg).digest()
    h = hashlib.sha256(b'\x00' * 8 + mh + salt).digest()
    db = b'\x00' * (em_len - len(salt) - 32 - 2) + b'\x01' + salt
    masked = bytes(a ^ b for a, b in zip(db, mgf1(h, len(db))))
    masked = bytes([masked[0] & (0xff >> (8 * em_len - em_bits))]) + masked[1:]
    return masked + h + b'\xbc'


def sqrt_mod(a, p):  # Tonelli-Shanks
    q, s = p - 1, 0
    while q % 2 == 0:
        q //= 2
        s += 1
    z = 2
    while pow(z, (p - 1) // 2, p) != p - 1:
        z += 1
    m, c, t, r = s, pow(z, q, p), pow(a, q, p), pow(a, (q + 1) // 2, p)
    while t != 1:
        i, t2 = 0, t
        while t2 != 1:
            t2 = t2 * t2 % p
            i += 1
        b = pow(c, 1 << (m - i - 1), p)
        m, c, t, r = i, b * b % p, t * b * b % p, r * b % p
    return r


def h(x, k):
    return x.to_bytes(k, 'big').hex()


def case(name, kind, n, k, e, msg, sig):
    print('NAME = %s\nKIND = %s\nN = %s\nE = %s\nMSG = %s\nSIG = %s\n'
          % (name, kind, h(n, k), e, msg.hex(), h(sig, k)))


print('# Crafted RSA signatures that verify except for one check; '
      'tools/crypto-vectors/rsa_crafted.py.\n')

# 1. e = 2.
p = prime(2048)
msg = 0
while True:
    m = b'even exponent %d' % msg
    em = pkcs1(m, 256)
    if pow(em, (p - 1) // 2, p) == 1:
        break
    msg += 1
s = sqrt_mod(em, p)
assert pow(s, 2, p) == em
case('even_exponent', 'pkcs1', p, 256, '02', m, s)

# 2. A 2047-bit prime, e = 3.
p = prime(2047, cond=lambda p: p % 3 == 2)
m = b'short modulus'
em = pkcs1(m, 256)
assert em < p
case('short_modulus', 'pkcs1', p, 256, '03', m, pow(em, pow(3, -1, p - 1), p))

# 3. PSS, 2049-bit prime with its second byte 0xff, e = 3.
p = prime(2049, top=0xff << (2048 - 8), cond=lambda p: p % 3 == 2)
m = b'pss top byte'
salt = bytes(rng.getrandbits(8) for _ in range(32))
em = int.from_bytes(pss(m, 2048, salt), 'big')
for name, v in (('pss_control', em), ('pss_top_byte', (1 << 2048) + em)):
    assert v < p
    s = pow(v, pow(3, -1, p - 1), p)
    assert pow(s, 3, p) == v
    case(name, 'pss', p, 257, '03', m, s)
