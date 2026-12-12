"""PSS signatures at the ends of the salt length (review P10C-3 and P10C-14).

Over rsa_crafted.rsp's 2049-bit prime modulus (e = 3, emLen = 256, so the largest salt
is emLen - hLen - 2 = 222):
- salt_max: a valid signature with a 222-byte salt;
- salt_overflow: an encoded message MGF1(H) || H || 0xbc with H[0] = 1, whose DB unmasks
  to all zeros. With a salt length near SIZE_MAX, `hLen + sLen + 2` wraps, and a
  verifier that sums it reads past the message.

    python3 tools/crypto-vectors/rsa_pss_salt.py > libraries/security/crypto/tests/vectors/rsa_pss_salt.rsp

Deterministic (fixed salt, fixed search for H).
"""
import hashlib
import pathlib

here = pathlib.Path(__file__).resolve()
vectors = here.parents[2] / 'libraries/security/crypto/tests/vectors/rsa_crafted.rsp'


def mgf1(seed, n):
    out = b''
    c = 0
    while len(out) < n:
        out += hashlib.sha256(seed + c.to_bytes(4, 'big')).digest()
        c += 1
    return out[:n]


def control_modulus():
    name = None
    for line in vectors.read_text().splitlines():
        if line.startswith('NAME = '):
            name = line[7:]
        elif line.startswith('N = ') and name == 'pss_control':
            return int(line[4:], 16)
    raise SystemExit('pss_control not found in ' + str(vectors))


p = control_modulus()
k, em_len, h_len = 257, 256, 32
d = pow(3, -1, p - 1)
msg = b'pss salt length'
mh = hashlib.sha256(msg).digest()


def case(name, salt_len, em):
    v = int.from_bytes(em, 'big')
    assert v < p
    s = pow(v, d, p)
    assert pow(s, 3, p) == v
    print('NAME = %s\nSALT = %d\nN = %s\nE = 03\nMSG = %s\nSIG = %s\n'
          % (name, salt_len, p.to_bytes(k, 'big').hex(), msg.hex(), s.to_bytes(k, 'big').hex()))


print('# PSS salt-length edges; tools/crypto-vectors/rsa_pss_salt.py.\n')

salt = bytes((7 * i + 1) & 0xff for i in range(em_len - h_len - 2))
h = hashlib.sha256(b'\x00' * 8 + mh + salt).digest()
db = b'\x01' + salt
assert len(db) == em_len - h_len - 1
masked = bytes(a ^ b for a, b in zip(db, mgf1(h, len(db))))
case('salt_max', len(salt), masked + h + b'\xbc')

i = 0
while True:
    h = bytes([1]) + hashlib.sha256(i.to_bytes(8, 'big')).digest()[1:]
    em = mgf1(h, em_len - h_len - 1) + h + b'\xbc'
    if int.from_bytes(em, 'big') < p:
        break
    i += 1
case('salt_overflow', 32, em)
