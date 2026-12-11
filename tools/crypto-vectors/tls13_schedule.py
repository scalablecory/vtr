#!/usr/bin/env python3
"""Writes TLS 1.3 key-schedule vectors (RFC 8446 7.1 to 7.3, 4.6.1) for SHA-256 and
SHA-384, computed with Python's hashlib and hmac (an implementation independent of the
vtr code), for the parts RFC 8448 does not cover: every SHA-384 secret, the KeyUpdate
secret (7.2), external binder keys, and 32-byte traffic keys. The inputs are fixed
strings hashed or repeated; see `inputs` below.

    tools/crypto-vectors/tls13_schedule.py OUT.txt
"""
import hashlib
import hmac
import sys


def extract(h, salt, ikm):
    if not salt:
        salt = bytes(h().digest_size)
    return hmac.new(salt, ikm, h).digest()


def expand(h, prk, info, n):
    out, t, i = b'', b'', 1
    while len(out) < n:
        t = hmac.new(prk, t + info + bytes([i]), h).digest()
        out += t
        i += 1
    return out[:n]


def expand_label(h, secret, label, context, n):
    full = b'tls13 ' + label
    info = n.to_bytes(2, 'big') + bytes([len(full)]) + full + bytes([len(context)]) + context
    return expand(h, secret, info, n)


def derive(h, secret, label, th):
    return expand_label(h, secret, label, th, h().digest_size)


def section(name, h, key_size, psk):
    hl = h().digest_size
    empty = h(b'').digest()
    ths = {k: h(k.encode()).digest() for k in ('ch', 'ch_sh', 'ch_sfin', 'ch_cfin')}
    ecdhe = bytes(range(0x40, 0x40 + 32))
    nonce = bytes([0, 1])
    early = extract(h, b'', psk if psk else bytes(hl))
    hs = extract(h, derive(h, early, b'derived', empty), ecdhe)
    master = extract(h, derive(h, hs, b'derived', empty), bytes(hl))
    c_ap = derive(h, master, b'c ap traffic', ths['ch_sfin'])
    s_hs = derive(h, hs, b's hs traffic', ths['ch_sh'])
    fk = expand_label(h, s_hs, b'finished', b'', hl)
    upd1 = expand_label(h, c_ap, b'traffic upd', b'', hl)
    res = derive(h, master, b'res master', ths['ch_cfin'])
    rows = [
        ('psk', psk.hex()), ('ecdhe', ecdhe.hex()), ('nonce', nonce.hex()),
        ('th_ch', ths['ch'].hex()), ('th_ch_sh', ths['ch_sh'].hex()),
        ('th_ch_sfin', ths['ch_sfin'].hex()), ('th_ch_cfin', ths['ch_cfin'].hex()),
        ('early', early.hex()),
        ('ext_binder', derive(h, early, b'ext binder', empty).hex()),
        ('res_binder', derive(h, early, b'res binder', empty).hex()),
        ('c_e_traffic', derive(h, early, b'c e traffic', ths['ch']).hex()),
        ('e_exp_master', derive(h, early, b'e exp master', ths['ch']).hex()),
        ('handshake', hs.hex()),
        ('c_hs_traffic', derive(h, hs, b'c hs traffic', ths['ch_sh']).hex()),
        ('s_hs_traffic', s_hs.hex()),
        ('master', master.hex()),
        ('c_ap_traffic', c_ap.hex()),
        ('s_ap_traffic', derive(h, master, b's ap traffic', ths['ch_sfin']).hex()),
        ('exp_master', derive(h, master, b'exp master', ths['ch_sfin']).hex()),
        ('res_master', res.hex()),
        ('finished_key', fk.hex()),
        ('verify_data', hmac.new(fk, ths['ch_sfin'], h).digest().hex()),
        ('traffic_upd_1', upd1.hex()),
        ('traffic_upd_2', expand_label(h, upd1, b'traffic upd', b'', hl).hex()),
        ('resumption_psk', expand_label(h, res, b'resumption', nonce, hl).hex()),
        ('key', expand_label(h, c_ap, b'key', b'', key_size).hex()),
        ('iv', expand_label(h, c_ap, b'iv', b'', 12).hex()),
        # Over 255 bytes: the HkdfLabel length's high byte is not zero.
        ('long_300', expand_label(h, c_ap, b'long', b'ctx', 300).hex()),
    ]
    return '[section = %s]\n\n' % name + ''.join('%s = %s\n' % r for r in rows) + '\n'


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    with open(argv[1], 'w', encoding='ascii') as f:
        f.write('# TLS 1.3 key schedule, computed by tools/crypto-vectors/tls13_schedule.py\n'
                '# with Python hashlib/hmac. Values are hex; th_* are transcript hashes.\n\n')
        f.write(section('sha256', hashlib.sha256, 16, b''))
        f.write(section('sha256_psk', hashlib.sha256, 32, bytes(range(32))))
        f.write(section('sha384', hashlib.sha384, 32, b''))
        f.write(section('sha384_psk', hashlib.sha384, 32, bytes(range(48))))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
