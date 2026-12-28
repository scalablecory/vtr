#!/usr/bin/env python3
"""Generates the x509 library's test certificates (libraries/security/x509/tests/certs).

Usage: generate.py OUTDIR   (then copy OUTDIR/*.der into the tests' certs directory)

Certificates are assembled with a small DER encoder, so the malformed and out-of-profile
variants the tests need (v1 and v2, bad serials, duplicate or critical extensions, odd
times, wrong algorithm parameters) can be written, and signed with pyca/cryptography.
EC and Ed25519 keys are fixed (derived from constants); RSA keys are fresh on each run,
so a regeneration changes the RSA certificates' bytes but not what they test. Every
certificate is valid at the tests' time, 2026-06-01T00:00:00Z, unless its name says
otherwise. The tests describe what each one is for; NAMES below lists them.
"""
import datetime
import hashlib
import pathlib
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519, padding, rsa

# --- DER -------------------------------------------------------------------------------


def tlv(tag, content):
    n = len(content)
    if n < 0x80:
        length = bytes([n])
    else:
        b = n.to_bytes((n.bit_length() + 7) // 8, 'big')
        length = bytes([0x80 | len(b)]) + b
    return bytes([tag]) + length + content


def seq(*items):
    return tlv(0x30, b''.join(items))


def set_(*items):
    return tlv(0x31, b''.join(items))


def integer(n):
    length = max(1, (n.bit_length() + 8) // 8) if n >= 0 else ((-n - 1).bit_length() + 8) // 8
    return tlv(0x02, n.to_bytes(length, 'big', signed=True))


def raw_integer(content):
    return tlv(0x02, content)


def oid(dotted):
    parts = [int(p) for p in dotted.split('.')]
    out = bytearray([parts[0] * 40 + parts[1]])
    for p in parts[2:]:
        enc = [p & 0x7f]
        p >>= 7
        while p:
            enc.append(0x80 | (p & 0x7f))
            p >>= 7
        out += bytes(reversed(enc))
    return tlv(0x06, bytes(out))


def null():
    return b'\x05\x00'


def boolean(v):
    return tlv(0x01, b'\xff' if v else b'\x00')


def octets(b):
    return tlv(0x04, b)


def bits(b, unused=0):
    return tlv(0x03, bytes([unused]) + b)


def utf8(s):
    return tlv(0x0c, s.encode())


def ia5(s):
    return tlv(0x16, s.encode())


def ctx(n, content, constructed=True):
    return tlv((0xa0 if constructed else 0x80) | n, content)


def utc_time(t):
    return tlv(0x17, t.strftime('%y%m%d%H%M%SZ').encode())


def gen_time(t):
    return tlv(0x18, t.strftime('%Y%m%d%H%M%SZ').encode())


def time(t):
    return utc_time(t) if t.year < 2050 else gen_time(t)


def name(*attrs):
    """attrs: (short type, value) pairs, one RDN each."""
    return seq(*(set_(seq(oid(NAME_TYPES[t]), utf8(v))) for t, v in attrs))


NAME_TYPES = {'CN': '2.5.4.3', 'O': '2.5.4.10', 'C': '2.5.4.6', 'OU': '2.5.4.11',
              'DC': '0.9.2342.19200300.100.1.25'}
STRING_TAGS = {'utf8': 0x0c, 'printable': 0x13, 'ia5': 0x16, 'bmp': 0x1e}


def typed_name(*attrs):
    """attrs: (short type, string type, value) triples, one RDN each."""
    def value(kind, v):
        return tlv(STRING_TAGS[kind], v.encode('utf-16-be') if kind == 'bmp' else v.encode())
    return seq(*(set_(seq(oid(NAME_TYPES[t]), value(k, v))) for t, k, v in attrs))


# --- algorithms and keys ----------------------------------------------------------------

SHA = {1: hashes.SHA1, 256: hashes.SHA256, 384: hashes.SHA384, 512: hashes.SHA512}
HASH_OID = {256: '2.16.840.1.101.3.4.2.1', 384: '2.16.840.1.101.3.4.2.2',
            512: '2.16.840.1.101.3.4.2.3'}


def pss_params(h, salt=None, trailer=False, no_hash=False, mgf_hash=None, hash_null=False):
    """no_hash: hashAlgorithm absent (the SHA-1 default); mgf_hash: MGF1's hash, if not h;
    hash_null: the hash AlgorithmIdentifiers carry NULL parameters."""
    def hash_id(n):
        return seq(oid(HASH_OID[n]), null()) if hash_null else seq(oid(HASH_OID[n]))
    params = [] if no_hash else [ctx(0, hash_id(h))]
    params += [ctx(1, seq(oid('1.2.840.113549.1.1.8'), hash_id(mgf_hash or h))),
               ctx(2, integer(h // 8 if salt is None else salt))]
    if trailer:
        params.append(ctx(3, integer(1)))
    return seq(*params)


ALG = {
    'ecdsa256': seq(oid('1.2.840.10045.4.3.2')),
    'ecdsa384': seq(oid('1.2.840.10045.4.3.3')),
    'ecdsa512': seq(oid('1.2.840.10045.4.3.4')),  # outside the profile
    'ecdsa1': seq(oid('1.2.840.10045.4.1')),  # ecdsa-with-SHA1: outside the profile
    'rsa1': seq(oid('1.2.840.113549.1.1.5'), null()),  # sha1WithRSAEncryption: outside
    'md5rsa': seq(oid('1.2.840.113549.1.1.4'), null()),  # md5WithRSAEncryption: outside
    'ed25519': seq(oid('1.3.101.112')),
    'rsa256': seq(oid('1.2.840.113549.1.1.11'), null()),
    'rsa384': seq(oid('1.2.840.113549.1.1.12'), null()),
    'rsa512': seq(oid('1.2.840.113549.1.1.13'), null()),
    'pss256': seq(oid('1.2.840.113549.1.1.10'), pss_params(256)),
    'pss384': seq(oid('1.2.840.113549.1.1.10'), pss_params(384)),
    'pss512': seq(oid('1.2.840.113549.1.1.10'), pss_params(512)),
}


class Key:
    def __init__(self, private):
        self.private = private

    def spki(self):
        return self.private.public_key().public_bytes(
            serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)

    def key_id(self):
        return hashlib.sha1(self.spki()).digest()

    def sign(self, tbs, alg):
        p = self.private
        if alg.startswith('ecdsa'):
            return p.sign(tbs, ec.ECDSA(SHA[int(alg[5:])]()))
        if alg == 'ed25519':
            return p.sign(tbs)
        if alg.startswith('rsa'):
            return p.sign(tbs, padding.PKCS1v15(), SHA[int(alg[3:])]())
        if alg.startswith('pss'):
            h = SHA[int(alg[3:])]
            return p.sign(tbs, padding.PSS(mgf=padding.MGF1(h()), salt_length=h.digest_size), h())
        raise ValueError(alg)


def ec_key(d, curve=ec.SECP256R1):
    return Key(ec.derive_private_key(d, curve()))


K_ROOT = ec_key(1001)
K_ICA = ec_key(1002)
K_ICA2 = ec_key(1003)
K_LEAF = ec_key(1004)
K_OTHER = ec_key(1005)
K_ROOT384 = ec_key(1006, ec.SECP384R1)
K_ED_ROOT = Key(ed25519.Ed25519PrivateKey.from_private_bytes(bytes(range(32))))
K_ED_LEAF = Key(ed25519.Ed25519PrivateKey.from_private_bytes(bytes(range(1, 33))))
K_RSA = Key(rsa.generate_private_key(public_exponent=65537, key_size=2048))
K_RSA1024 = Key(rsa.generate_private_key(public_exponent=65537, key_size=1024))

# --- extensions ------------------------------------------------------------------------


def ext(oid_s, value, critical=False):
    return seq(oid(oid_s), *( [boolean(True)] if critical else []), octets(value))


def bc(ca, pathlen=None, critical=True, explicit_false=False):
    items = []
    if ca:
        items.append(boolean(True))
    elif explicit_false:
        items.append(boolean(False))
    if pathlen is not None:
        items.append(integer(pathlen))
    return ext('2.5.29.19', seq(*items), critical)


KU_BITS = {'digitalSignature': 0, 'keyEncipherment': 2, 'keyCertSign': 5, 'cRLSign': 6}


def ku(*names, critical=True):
    if not names:
        return ext('2.5.29.15', bits(b'', 0), critical)
    v = 0
    for n in names:
        v |= 1 << (15 - KU_BITS[n])
    nbits = 16 - (v & -v).bit_length() + 1  # through the last set bit
    nbytes = (nbits + 7) // 8
    data = (v >> (16 - nbytes * 8)).to_bytes(nbytes, 'big')
    return ext('2.5.29.15', bits(data, nbytes * 8 - nbits), critical)


EKU = {'serverAuth': '1.3.6.1.5.5.7.3.1', 'clientAuth': '1.3.6.1.5.5.7.3.2',
       'any': '2.5.29.37.0'}


def eku(*names, critical=False):
    return ext('2.5.29.37', seq(*(oid(EKU[n]) for n in names)), critical)


def general_name(kind, v):
    if kind == 'dns':
        return tlv(0x82, v.encode())
    if kind == 'ip':
        return tlv(0x87, v)
    if kind == 'email':
        return tlv(0x81, v.encode())
    if kind == 'uri':
        return tlv(0x86, v.encode())
    if kind == 'dir':
        return ctx(4, v)
    raise ValueError(kind)


def san(*names, critical=False):
    return ext('2.5.29.17', seq(*(general_name(k, v) for k, v in names)), critical)


def subtrees(names):
    return b''.join(seq(general_name(k, v)) for k, v in names)


def nc(permitted=None, excluded=None, critical=True):
    items = []
    if permitted is not None:
        items.append(ctx(0, subtrees(permitted)))
    if excluded is not None:
        items.append(ctx(1, subtrees(excluded)))
    return ext('2.5.29.30', seq(*items), critical)


def ski(key, critical=False):
    return ext('2.5.29.14', octets(key.key_id()), critical)


def aki(key, critical=False):
    return ext('2.5.29.35', seq(tlv(0x80, key.key_id())), critical)


def ip4(s):
    return bytes(int(x) for x in s.split('.'))


def ip6(s):
    import ipaddress
    return ipaddress.IPv6Address(s).packed


# --- certificates ----------------------------------------------------------------------

T = datetime.datetime
NB = T(2025, 1, 1)
NA = T(2030, 1, 1)
NOW = T(2026, 6, 1)

N_ROOT = name(('CN', 'vtr test root'))
N_ROOT_V1 = name(('CN', 'vtr test v1 root'))
N_ICA = name(('CN', 'vtr test ica'))
N_ICA2 = name(('CN', 'vtr test ica 2'))
N_NC = name(('CN', 'vtr test constrained ica'))
N_LOOP = name(('CN', 'vtr test loop'))
N_LEAF = name(('CN', 'leaf'))
EMPTY = seq()

serials = iter(range(0x1000, 0x10000))


def cert(subject, issuer, key, issuer_key, exts=(), *, alg='ecdsa256', outer_alg=None,
         version=3, serial=None, nb=NB, na=NA, nb_enc=None, na_enc=None, spki=None,
         extra=b'', bad_signer=None, sign_as=None, version_raw=None, unique_ids=b'',
         ext_block=None, signature_bits=None):
    """version_raw: the [0] element as given; unique_ids: encoded issuerUniqueID and
    subjectUniqueID; ext_block: the [3] element as given (instead of exts);
    signature_bits: a function from the signature to the signatureValue element."""
    tbs_items = []
    if version_raw is not None:
        tbs_items.append(version_raw)
    elif version is not None and version != 1:
        tbs_items.append(ctx(0, integer(version - 1)))
    elif version == 1 and extra == b'explicit-v1':
        tbs_items.append(ctx(0, integer(0)))
    tbs_items.append(serial if isinstance(serial, bytes) else integer(next(serials)
                                                                      if serial is None else serial))
    tbs_items.append(ALG[alg] if isinstance(alg, str) else alg)
    tbs_items.append(issuer)
    tbs_items.append(seq(nb_enc or time(nb), na_enc or time(na)))
    tbs_items.append(subject)
    tbs_items.append(spki or key.spki())
    tbs_items.append(unique_ids)
    if ext_block is not None:
        tbs_items.append(ext_block)
    elif exts:
        tbs_items.append(ctx(3, seq(*exts)))
    tbs = seq(*tbs_items)
    sign_alg = sign_as or (alg if isinstance(alg, str) and alg not in ('ecdsa512', 'md5rsa')
                           else 'ecdsa256')
    signature = (bad_signer or issuer_key).sign(tbs, sign_alg)
    outer = outer_alg if outer_alg is not None else (ALG[alg] if isinstance(alg, str) else alg)
    sig = signature_bits(signature) if signature_bits else bits(signature)
    return seq(tbs, ALG[outer] if isinstance(outer, str) else outer, sig)


def ca_exts(key, issuer_key=None, pathlen=None):
    e = [bc(True, pathlen), ku('keyCertSign', 'cRLSign'), ski(key)]
    if issuer_key is not None:
        e.append(aki(issuer_key))
    return e


LEAF_SAN = san(('dns', 'example.com'), ('dns', 'www.example.com'), ('dns', '*.wild.example.com'),
               ('ip', ip4('192.0.2.1')), ('ip', ip6('2001:db8::1')))


def leaf_exts(issuer_key, key=K_LEAF, *, names=LEAF_SAN, usage=('digitalSignature',),
              purposes=('serverAuth',), with_aki=True):
    e = []
    if usage is not None:
        e.append(ku(*usage))
    if purposes is not None:
        e.append(eku(*purposes))
    if names is not None:
        e.append(names)
    e.append(ski(key))
    if with_aki:
        e.append(aki(issuer_key))
    return e


def build():
    c = {}
    # The base chain: root -> ica -> leaf.
    c['root'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT))
    c['ica'] = cert(N_ICA, N_ROOT, K_ICA, K_ROOT, ca_exts(K_ICA, K_ROOT))
    c['leaf'] = cert(N_LEAF, N_ICA, K_LEAF, K_ICA, leaf_exts(K_ICA), nb=T(2025, 6, 1),
                     na=T(2029, 6, 1))

    # Leaf variants (issued by ica).
    def leaf(**kw):
        exts = kw.pop('exts', None)
        return cert(kw.pop('subject', N_LEAF), N_ICA, kw.pop('key', K_LEAF), K_ICA,
                    exts if exts is not None else leaf_exts(K_ICA), **kw)
    c['leaf_expired'] = leaf(nb=T(2025, 1, 1), na=T(2026, 1, 1))
    c['leaf_not_yet_valid'] = leaf(nb=T(2027, 1, 1), na=T(2029, 1, 1))
    c['leaf_ku_no_digital_signature'] = leaf(exts=leaf_exts(K_ICA, usage=('keyEncipherment',)))
    c['leaf_no_ku'] = leaf(exts=leaf_exts(K_ICA, usage=None))
    c['leaf_eku_client'] = leaf(exts=leaf_exts(K_ICA, purposes=('clientAuth',)))
    c['leaf_eku_any'] = leaf(exts=leaf_exts(K_ICA, purposes=('any',)))
    c['leaf_eku_server_client'] = leaf(exts=leaf_exts(K_ICA, purposes=('clientAuth', 'serverAuth')))
    c['leaf_no_eku'] = leaf(exts=leaf_exts(K_ICA, purposes=None))
    c['leaf_no_aki'] = leaf(exts=leaf_exts(K_ICA, with_aki=False))
    c['leaf_no_san'] = leaf(subject=name(('CN', 'example.com')), exts=leaf_exts(K_ICA, names=None))
    c['leaf_ca'] = leaf(exts=[bc(True)] + leaf_exts(K_ICA, usage=('digitalSignature', 'keyCertSign')))
    c['leaf_ecdsa_sha512'] = leaf(alg='ecdsa512')
    c['leaf_wrong_signer'] = leaf(bad_signer=K_OTHER)
    c['leaf_wildcards'] = leaf(exts=leaf_exts(K_ICA, names=san(('dns', '*'), ('dns', '*.com'),
                                                              ('dns', '*.Example.ORG'))))
    c['leaf_email_uri_only'] = leaf(exts=leaf_exts(K_ICA, names=san(
        ('email', 'a@example.com'), ('uri', 'https://example.com/'))))

    # Parse-level variants (signed by ica; the signature is incidental).
    c['v1_leaf'] = leaf(version=1, exts=[])
    c['v1_explicit'] = leaf(version=1, exts=[], extra=b'explicit-v1')
    c['v2_leaf'] = leaf(version=2, exts=[])
    c['v1_with_extensions'] = leaf(version=1)
    c['signature_algorithm_mismatch'] = leaf(outer_alg='ecdsa384')
    c['serial_zero'] = leaf(serial=0)
    c['serial_negative'] = leaf(serial=-5)
    c['serial_20_octets'] = leaf(serial=(1 << 159) | 12345)  # 21 content octets, 20 of value
    c['serial_21_octets'] = leaf(serial=(1 << 167) | 12345)
    c['empty_issuer'] = cert(N_LEAF, EMPTY, K_LEAF, K_ICA, leaf_exts(K_ICA))
    c['ca_empty_subject'] = cert(EMPTY, N_ROOT, K_ICA, K_ROOT,
                                 ca_exts(K_ICA, K_ROOT) + [san(('dns', 'ca.example.com'), critical=True)])
    c['empty_subject_san_critical'] = leaf(subject=EMPTY, exts=leaf_exts(K_ICA, names=san(
        ('dns', 'example.com'), critical=True)))
    c['empty_subject_san_noncritical'] = leaf(subject=EMPTY)
    c['duplicate_extension'] = leaf(exts=leaf_exts(K_ICA) + [san(('dns', 'example.com'))])
    c['unknown_critical_extension'] = leaf(exts=leaf_exts(K_ICA) + [
        ext('1.3.6.1.4.1.55555.1', null(), critical=True)])
    c['unknown_noncritical_extension'] = leaf(exts=leaf_exts(K_ICA) + [
        ext('1.3.6.1.4.1.55555.1', null())])
    c['bc_explicit_false'] = leaf(exts=[bc(False, explicit_false=True)] + leaf_exts(K_ICA))
    c['ku_empty'] = leaf(exts=[ku()] + leaf_exts(K_ICA, usage=None))
    # Review P10C-4: DER drops a named bit list's trailing zero bits (X.690 11.2.2).
    c['ku_trailing_zero_bits'] = leaf(exts=[ext('2.5.29.15', bits(b'\x80', 0), True)] +
                                      leaf_exts(K_ICA, usage=None))
    c['ku_trailing_zero_octet'] = leaf(exts=[ext('2.5.29.15', bits(b'\x80\x00', 7), True)] +
                                       leaf_exts(K_ICA, usage=None))
    c['ku_decipher_only'] = leaf(exts=[ext('2.5.29.15', bits(b'\x88\x80', 7), True)] +
                                 leaf_exts(K_ICA, usage=None))
    # Review P10C-5: pathLenConstraint without cA (RFC 5280 4.2.1.9).
    c['bc_pathlen_not_ca'] = leaf(exts=[bc(False, pathlen=0)] + leaf_exts(K_ICA))
    c['ku_cert_sign_not_ca'] = leaf(exts=leaf_exts(K_ICA, usage=('digitalSignature', 'keyCertSign')))
    c['eku_empty'] = leaf(exts=[ext('2.5.29.37', seq())] + leaf_exts(K_ICA, purposes=None))
    c['san_underscore'] = leaf(exts=leaf_exts(K_ICA, names=san(('dns', 'a_b.example.com'))))
    c['san_partial_wildcard'] = leaf(exts=leaf_exts(K_ICA, names=san(('dns', 'f*.example.com'))))
    c['san_wildcard_not_leftmost'] = leaf(exts=leaf_exts(K_ICA, names=san(('dns', 'a.*.example.com'))))
    c['san_ip_in_dns'] = leaf(exts=leaf_exts(K_ICA, names=san(('dns', '192.0.2.1'))))
    c['san_bad_ip_length'] = leaf(exts=leaf_exts(K_ICA, names=san(('ip', b'\x01\x02\x03\x04\x05'))))
    c['san_empty'] = leaf(exts=leaf_exts(K_ICA, names=ext('2.5.29.17', seq())))
    c['nc_in_leaf'] = leaf(exts=leaf_exts(K_ICA) + [nc(permitted=[('dns', 'example.com')])])
    c['aki_no_key_id'] = leaf(exts=leaf_exts(K_ICA, with_aki=False) + [ext('2.5.29.35', seq(
        ctx(1, general_name('dir', N_ROOT)), tlv(0x82, b'\x10\x01')))])
    c['aki_critical'] = leaf(exts=leaf_exts(K_ICA, with_aki=False) + [aki(K_ICA, critical=True)])
    c['ski_critical'] = leaf(exts=[ku('digitalSignature'), LEAF_SAN, ski(K_LEAF, critical=True),
                                   aki(K_ICA)])
    c['aia_malformed'] = leaf(exts=leaf_exts(K_ICA) + [ext('1.3.6.1.5.5.7.1.1', seq(oid('1.2.3')))])
    c['aia_critical'] = leaf(exts=leaf_exts(K_ICA) + [ext('1.3.6.1.5.5.7.1.1', seq(seq(
        oid('1.3.6.1.5.5.7.48.2'), general_name('uri', 'http://example.com/ca.der'))), critical=True)])
    c['aia_ok'] = leaf(exts=leaf_exts(K_ICA) + [ext('1.3.6.1.5.5.7.1.1', seq(seq(
        oid('1.3.6.1.5.5.7.48.2'), general_name('uri', 'http://example.com/ca.der'))))])
    c['time_utc_2049'] = leaf(na=T(2049, 12, 31, 23, 59, 59))
    c['time_generalized_2050'] = leaf(na=T(2050, 1, 1))
    c['time_generalized_before_2050'] = leaf(na_enc=gen_time(T(2030, 1, 1)))
    c['time_fraction'] = leaf(na_enc=tlv(0x18, b'20300101000000.5Z'))
    c['time_offset'] = leaf(na_enc=tlv(0x17, b'300101000000+0000'))
    c['time_no_seconds'] = leaf(na_enc=tlv(0x17, b'3001010000Z'))
    c['time_feb29_2027'] = leaf(na_enc=tlv(0x17, b'270229000000Z'))
    c['time_feb29_2028'] = leaf(na_enc=tlv(0x17, b'280229000000Z'))
    c['time_hour_24'] = leaf(na_enc=tlv(0x17, b'300101240000Z'))
    explicit_curve = seq(seq(oid('1.2.840.10045.2.1'), seq(integer(1))),
                         bits(K_LEAF.spki()[-65:]))
    c['key_explicit_curve'] = leaf(spki=explicit_curve)
    compressed = K_LEAF.private.public_key().public_bytes(serialization.Encoding.X962,
                                                         serialization.PublicFormat.CompressedPoint)
    c['key_compressed_point'] = leaf(spki=seq(seq(oid('1.2.840.10045.2.1'),
                                                  oid('1.2.840.10045.3.1.7')), bits(compressed)))
    c['key_point_wrong_length'] = leaf(spki=seq(seq(oid('1.2.840.10045.2.1'),
                                                    oid('1.2.840.10045.3.1.7')),
                                                bits(K_LEAF.spki()[-64:])))
    c['key_rsa1024'] = leaf(key=K_RSA1024)
    c['key_ed25519_with_params'] = leaf(spki=seq(seq(oid('1.3.101.112'), null()),
                                                 bits(K_ED_LEAF.spki()[-32:])))

    # Other algorithms: a P-384 root, an RSA root signing with PKCS#1 v1.5 and PSS, Ed25519.
    c['root384'] = cert(name(('CN', 'vtr test root p384')), name(('CN', 'vtr test root p384')),
                        K_ROOT384, K_ROOT384, ca_exts(K_ROOT384), alg='ecdsa384')
    c['leaf384'] = cert(N_LEAF, name(('CN', 'vtr test root p384')), K_LEAF, K_ROOT384,
                        leaf_exts(K_ROOT384), alg='ecdsa384')
    # ECDSA with the other curve's hash (review P10C-6: the verifier hashes with the
    # signature algorithm's hash, not the curve's).
    c['leaf_p384_sha256'] = cert(N_LEAF, name(('CN', 'vtr test root p384')), K_LEAF, K_ROOT384,
                                 leaf_exts(K_ROOT384), alg='ecdsa256')
    c['leaf_p256_sha384'] = cert(N_LEAF, N_ICA, K_LEAF, K_ICA, leaf_exts(K_ICA), alg='ecdsa384')
    n_rsa = name(('CN', 'vtr test root rsa'))
    c['root_rsa'] = cert(n_rsa, n_rsa, K_RSA, K_RSA, ca_exts(K_RSA), alg='rsa256')
    for a in ('rsa256', 'rsa384', 'rsa512', 'pss256', 'pss384', 'pss512'):
        c['leaf_' + a] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA), alg=a)
    c['leaf_rsa_key'] = cert(N_LEAF, N_ICA, K_RSA, K_ICA, leaf_exts(K_ICA, key=K_RSA))
    c['leaf_pss_salt_20'] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA),
                                 alg=seq(oid('1.2.840.113549.1.1.10'), pss_params(256, salt=20)),
                                 sign_as='rsa256')
    c['leaf_pss_trailer'] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA),
                                 alg=seq(oid('1.2.840.113549.1.1.10'), pss_params(256, trailer=True)),
                                 sign_as='rsa256')
    c['leaf_rsa_no_null'] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA),
                                 alg=seq(oid('1.2.840.113549.1.1.11')), sign_as='rsa256')
    n_ed = name(('CN', 'vtr test root ed25519'))
    c['root_ed25519'] = cert(n_ed, n_ed, K_ED_ROOT, K_ED_ROOT, ca_exts(K_ED_ROOT), alg='ed25519')
    c['leaf_ed25519'] = cert(N_LEAF, n_ed, K_ED_LEAF, K_ED_ROOT, leaf_exts(K_ED_ROOT, key=K_ED_LEAF),
                             alg='ed25519')

    # Intermediate variants: subject and key of ica, so `leaf` chains through each.
    def ica(exts, **kw):
        return cert(N_ICA, N_ROOT, kw.pop('key', K_ICA), K_ROOT, exts, **kw)
    # (keyCertSign without cA would not parse; these have no keyUsage.)
    c['ica_no_bc'] = ica([ski(K_ICA), aki(K_ROOT)])
    c['ica_not_ca'] = ica([bc(False), ku('digitalSignature'), ski(K_ICA), aki(K_ROOT)])
    c['ica_bc_noncritical'] = ica([bc(True, critical=False), ku('keyCertSign'), ski(K_ICA),
                                   aki(K_ROOT)])
    c['ica_ku_no_cert_sign'] = ica([bc(True), ku('digitalSignature', 'cRLSign'), ski(K_ICA),
                                    aki(K_ROOT)])
    c['ica_no_ku'] = ica([bc(True), ski(K_ICA), aki(K_ROOT)])
    c['ica_eku_client'] = ica(ca_exts(K_ICA, K_ROOT) + [eku('clientAuth')])
    c['ica_eku_server'] = ica(ca_exts(K_ICA, K_ROOT) + [eku('serverAuth')])
    c['ica_eku_any'] = ica(ca_exts(K_ICA, K_ROOT) + [eku('any')])
    c['ica_no_ski'] = ica([bc(True), ku('keyCertSign'), aki(K_ROOT)])
    c['ica_no_aki'] = ica([bc(True), ku('keyCertSign'), ski(K_ICA)])
    c['ica_expired'] = ica(ca_exts(K_ICA, K_ROOT), nb=T(2020, 1, 1), na=T(2026, 1, 1))
    c['ica_not_yet_valid'] = ica(ca_exts(K_ICA, K_ROOT), nb=T(2027, 1, 1))
    c['ica_pathlen0'] = ica(ca_exts(K_ICA, K_ROOT, pathlen=0))
    c['ica_wrong_key'] = ica(ca_exts(K_OTHER, K_ROOT), key=K_OTHER)
    c['ica_v1'] = ica([], version=1)
    c['ica_unknown_critical'] = ica(ca_exts(K_ICA, K_ROOT) + [
        ext('1.3.6.1.4.1.55555.1', null(), critical=True)])
    # Two levels: root -> ica -> ica2 -> leaf2.
    c['ica2'] = cert(N_ICA2, N_ICA, K_ICA2, K_ICA, ca_exts(K_ICA2, K_ICA))
    c['leaf2'] = cert(N_LEAF, N_ICA2, K_LEAF, K_ICA2, leaf_exts(K_ICA2))
    # A self-issued intermediate (key rollover): root -> ica (pathLen 0) -> ica_self -> leaf3.
    c['ica_self_issued'] = cert(N_ICA, N_ICA, K_ICA2, K_ICA, ca_exts(K_ICA2, K_ICA))
    c['leaf3'] = cert(N_LEAF, N_ICA, K_LEAF, K_ICA2, leaf_exts(K_ICA2))
    # Root variants.
    c['root_pathlen0'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT, pathlen=0))
    c['root_expired'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT), nb=T(2010, 1, 1),
                             na=T(2026, 1, 1))
    c['root_no_bc'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, [ski(K_ROOT)])
    c['root_eku_client'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT) + [eku('clientAuth')])
    c['root_v1'] = cert(N_ROOT_V1, N_ROOT_V1, K_ROOT, K_ROOT, version=1)
    c['root_serial_zero'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT), serial=0)
    # The root's name and key, issued by the P-384 root (a cross-sign held as an anchor).
    n384 = name(('CN', 'vtr test root p384'))
    c['root_cross'] = cert(N_ROOT, n384, K_ROOT, K_ROOT384, ca_exts(K_ROOT, K_ROOT384),
                           alg='ecdsa384')
    c['root_cross_no_aki'] = cert(N_ROOT, n384, K_ROOT, K_ROOT384, ca_exts(K_ROOT),
                                  alg='ecdsa384')
    c['ica_under_v1_root'] = cert(N_ICA, N_ROOT_V1, K_ICA, K_ROOT, ca_exts(K_ICA, K_ROOT))
    # The leaf directly under the root.
    c['leaf_under_root'] = cert(N_LEAF, N_ROOT, K_LEAF, K_ROOT, leaf_exts(K_ROOT))
    # A self-signed leaf trusted directly.
    c['self_signed_leaf'] = cert(N_LEAF, N_LEAF, K_LEAF, K_LEAF,
                                 [bc(True)] + leaf_exts(K_LEAF, usage=('digitalSignature',
                                                                       'keyCertSign'),
                                                        with_aki=False))
    # A loop of self-issued CAs that reaches no anchor (search bound tests).
    for i in range(3):
        c['loop%d' % i] = cert(N_LOOP, N_LOOP, K_ICA, K_ICA, ca_exts(K_ICA, K_ICA))
    c['leaf_under_loop'] = cert(N_LEAF, N_LOOP, K_LEAF, K_ICA, leaf_exts(K_ICA))

    # Name constraints: constrained CAs (subject N_NC, key ica's, issued by root) and
    # leaves under them.
    def nc_ca(constraint):
        return cert(N_NC, N_ROOT, K_ICA, K_ROOT, ca_exts(K_ICA, K_ROOT) + [constraint])
    c['nc_dns_permitted'] = nc_ca(nc(permitted=[('dns', 'example.com')]))
    # Mixed case in the constraint and in the names: the comparison ignores case.
    c['nc_dns_excluded'] = nc_ca(nc(excluded=[('dns', 'BAD.Example.com')]))
    c['nc_dns_noncritical'] = nc_ca(nc(permitted=[('dns', 'example.com')], critical=False))
    c['nc_ip_permitted'] = nc_ca(nc(permitted=[('ip', ip4('192.0.2.0') + ip4('255.255.255.0')),
                                               ('ip', ip6('2001:db8::') + ip6('ffff:ffff::'))]))
    c['nc_ip_excluded'] = nc_ca(nc(excluded=[('ip', ip4('192.0.2.0') + ip4('255.255.255.0'))]))
    c['nc_dn_permitted'] = nc_ca(nc(permitted=[('dir', name(('O', 'vtr')))]))
    c['nc_email_excluded'] = nc_ca(nc(excluded=[('email', 'example.com')]))
    c['nc_leading_period'] = nc_ca(nc(permitted=[('dns', '.example.com')]))
    c['nc_wildcard'] = nc_ca(nc(permitted=[('dns', '*.example.com')]))
    c['nc_bad_mask'] = nc_ca(nc(permitted=[('ip', ip4('192.0.2.0') + ip4('255.0.255.0'))]))
    # Four octets whose second half would be a valid mask: only the length is wrong.
    c['nc_ip_wrong_length'] = nc_ca(nc(permitted=[('ip', ip4('192.0.255.0'))]))
    c['nc_empty_permitted'] = nc_ca(ext('2.5.29.30', seq(ctx(0, b''))))
    c['nc_neither'] = nc_ca(ext('2.5.29.30', seq()))
    c['nc_with_minimum'] = nc_ca(ext('2.5.29.30', seq(ctx(0, seq(general_name('dns', 'example.com'),
                                                                   ctx(0, b'\x01', False))))))

    def nc_leaf(subject, *names):
        return cert(subject, N_NC, K_LEAF, K_ICA, leaf_exts(K_ICA, names=san(*names)))
    o_vtr = name(('O', 'vtr'), ('CN', 'a'))
    c['ncleaf_ok'] = nc_leaf(o_vtr, ('dns', 'a.example.com'), ('dns', 'example.com'),
                             ('ip', ip4('192.0.2.5')), ('ip', ip6('2001:db8::5')))
    c['ncleaf_dns_outside'] = nc_leaf(o_vtr, ('dns', 'a.example.org'))
    c['ncleaf_dns_suffix_not_label'] = nc_leaf(o_vtr, ('dns', 'notexample.com'))
    c['ncleaf_dns_excluded'] = nc_leaf(o_vtr, ('dns', 'x.Bad.example.com'))
    c['ncleaf_wildcard'] = nc_leaf(o_vtr, ('dns', '*.example.com'))
    c['ncleaf_ip_outside'] = nc_leaf(o_vtr, ('dns', 'a.example.com'), ('ip', ip4('198.51.100.1')))
    c['ncleaf_ip6_outside'] = nc_leaf(o_vtr, ('dns', 'a.example.com'), ('ip', ip6('2001:db9::1')))
    c['ncleaf_dn_outside'] = nc_leaf(name(('O', 'other'), ('CN', 'a')), ('dns', 'a.example.com'))
    c['ncleaf_dir_san_outside'] = nc_leaf(o_vtr, ('dns', 'a.example.com'),
                                          ('dir', name(('O', 'other'))))
    c['ncleaf_email'] = nc_leaf(o_vtr, ('dns', 'a.example.com'), ('email', 'x@example.com'))
    # Review P10C-2: directoryName subtrees compare per RFC 5280 7.1 (RFC 4518 preparation:
    # case folded, string type ignored, insignificant spaces dropped). An excluded
    # O=Evil (PrintableString); leaves whose subject differs only in encoding, case or
    # spaces fall inside it, and a value this profile cannot prepare (non-ASCII, BMPString)
    # fails closed.
    c['nc_dn_excluded'] = nc_ca(nc(excluded=[('dir', typed_name(('O', 'printable', 'Evil')))]))
    for label, kind, value in [('printable', 'printable', 'Evil'), ('utf8', 'utf8', 'Evil'),
                               ('upper', 'printable', 'EVIL'), ('spaces', 'utf8', '  evil\t '),
                               ('nonascii', 'utf8', 'Ｅvil'), ('bmp', 'bmp', 'Evil'),
                               ('other', 'printable', 'Evil Inc'), ('inner', 'utf8', 'E vil')]:
        c['ncleaf_dn_excluded_' + label] = nc_leaf(
            typed_name(('O', kind, value), ('CN', 'utf8', 'a')), ('dns', 'a.example.com'))
    c['ncleaf_dir_san_excluded_upper'] = nc_leaf(
        o_vtr, ('dns', 'a.example.com'), ('dir', typed_name(('O', 'utf8', 'EVIL'))))
    # A permitted O=vtr (UTF8String): O=VTR as a PrintableString is inside it.
    c['ncleaf_dn_permitted_upper'] = nc_leaf(
        typed_name(('O', 'printable', ' VTR'), ('CN', 'utf8', 'a')), ('dns', 'a.example.com'))
    c['ncleaf_dn_permitted_bmp'] = nc_leaf(
        typed_name(('O', 'bmp', 'vtr'), ('CN', 'utf8', 'a')), ('dns', 'a.example.com'))
    # domainComponent compares as a DNS label (RFC 5280 7.3), case-insensitively.
    c['nc_dc_excluded'] = nc_ca(nc(excluded=[('dir', typed_name(('DC', 'ia5', 'Example')))]))
    c['ncleaf_dc_upper'] = nc_leaf(typed_name(('DC', 'ia5', 'EXAMPLE'), ('CN', 'utf8', 'a')),
                                   ('dns', 'a.example.com'))
    # Review P10C-13: a self-issued leaf is not exempt from its issuer's constraints (RFC
    # 5280 6.1.3 b: the exemption is for self-issued intermediates).
    c['ncleaf_self_issued'] = cert(N_NC, N_NC, K_LEAF, K_ICA,
                                   leaf_exts(K_ICA, names=san(('dns', 'a.example.org'))))
    # An intermediate under a constrained CA, outside its constraints, and a leaf under it.
    c['nc_sub_ica_outside'] = cert(N_ICA2, N_NC, K_ICA2, K_ICA,
                                   ca_exts(K_ICA2, K_ICA) + [san(('dns', 'ca.example.org'))])
    c['nc_sub_leaf'] = cert(o_vtr, N_ICA2, K_LEAF, K_ICA2,
                            leaf_exts(K_ICA2, names=san(('dns', 'a.example.com'))))
    survey(c, leaf, ica, nc_ca, nc_leaf, o_vtr, n_rsa, n_ed)
    return c


def raw_name(*rdns):
    """rdns: lists of (short type, string tag, raw value octets), one list per RDN."""
    return seq(*(set_(*(seq(oid(NAME_TYPES[t]), tlv(tag, v)) for t, tag, v in rdn))
                 for rdn in rdns))


def rsa_spki(modulus, exponent=65537, params=True):
    alg = seq(oid('1.2.840.113549.1.1.1'), null()) if params else seq(oid('1.2.840.113549.1.1.1'))
    return seq(alg, bits(seq(integer(modulus), integer(exponent))))


def survey(c, leaf, ica, nc_ca, nc_leaf, o_vtr, n_rsa, n_ed):
    """The certificates for the gaps of research/protocols/compliance/surveys/x509.md; the
    comment before each names its row."""
    base = [ku('digitalSignature'), eku('serverAuth'), LEAF_SAN, ski(K_LEAF), aki(K_ICA)]

    def replacing(index, new):
        return base[:index] + [new] + base[index + 1:]

    # Row 9: an Extension's critical field encoded as an explicit FALSE (a DEFAULT).
    c['ext_critical_false'] = leaf(exts=replacing(2, seq(oid('2.5.29.17'), boolean(False), octets(
        seq(general_name('dns', 'example.com'))))))
    # Row 13: a signatureValue BIT STRING with unused bits (zero padding, so otherwise DER).
    c['signature_unused_bits'] = leaf(signature_bits=lambda s: bits(s + b'\x00', 7))
    # Row 15: Name structure.
    cn_leaf = set_(seq(oid(NAME_TYPES['CN']), utf8('leaf')))
    c['name_empty_rdn'] = leaf(subject=seq(cn_leaf, set_()))
    c['name_rdn_not_set'] = leaf(subject=seq(seq(seq(oid(NAME_TYPES['CN']), utf8('leaf')))))
    c['name_atv_short'] = leaf(subject=seq(set_(seq(oid(NAME_TYPES['CN'])))))
    c['name_atv_long'] = leaf(subject=seq(set_(seq(oid(NAME_TYPES['CN']), utf8('a'), utf8('b')))))
    # Row 16: attribute values valid for their string type. Each is O=<value>, CN=leaf.
    for label, tag, value in [
            ('printable_bad', 0x13, b'a@b'), ('printable_star_amp', 0x13, b'*.Smith & Co'),
            ('utf8_ok', 0x0c, 'Ünïcode ✓ 𝄞'.encode()), ('utf8_bad', 0x0c, b'\xc3\x28'),
            ('utf8_overlong', 0x0c, b'\xc0\xaf'), ('utf8_surrogate', 0x0c, b'\xed\xa0\x80'),
            ('utf8_above_max', 0x0c, b'\xf4\x90\x80\x80'), ('utf8_truncated', 0x0c, b'ab\xe2\x82'),
            ('bmp_ok', 0x1e, 'vtr ✓'.encode('utf-16-be')), ('bmp_odd', 0x1e, b'\x00a\x00'),
            ('bmp_surrogate', 0x1e, b'\xd8\x00\xdc\x00'),
            ('universal_ok', 0x1c, 'vtr'.encode('utf-32-be')),
            ('universal_bad_length', 0x1c, b'\x00\x00\x00a\x00'),
            ('universal_above_max', 0x1c, b'\x00\x11\x00\x00'),
            ('ia5_bad', 0x16, b'caf\xe9'), ('numeric_ok', 0x12, b'123 45'),
            ('numeric_bad', 0x12, b'12a'), ('visible_bad', 0x1a, b'a\x7f'),
            ('teletex', 0x14, b'caf\xe9')]:
        c['name_' + label] = leaf(subject=raw_name([('O', tag, value)], [('CN', 0x0c, b'leaf')]))
    c['issuer_bad_printable'] = cert(N_LEAF, raw_name([('CN', 0x13, b'vtr@ica')]), K_LEAF, K_ICA,
                                     leaf_exts(K_ICA))
    c['san_dir_bad_utf8'] = leaf(exts=replacing(2, san(('dns', 'example.com'), (
        'dir', raw_name([('O', 0x0c, b'\xff')])))))
    # Row 24: versions after v3.
    c['version_4'] = leaf(version=4)
    c['version_huge'] = leaf(version_raw=ctx(0, raw_integer(b'\x01' + bytes(9))))
    c['version_negative'] = leaf(version_raw=ctx(0, integer(-1)))
    # Row 26: issuerUniqueID [1] and subjectUniqueID [2] (IMPLICIT BIT STRING).
    uid1, uid2 = tlv(0x81, b'\x00\x01\x02'), tlv(0x82, b'\x04\x30')
    c['unique_ids_v3'] = leaf(unique_ids=uid1 + uid2)
    c['unique_id_subject_only'] = leaf(unique_ids=uid2)
    c['unique_ids_reversed'] = leaf(unique_ids=uid2 + uid1)
    c['unique_id_bad_bits'] = leaf(unique_ids=tlv(0x81, b'\x08\x00'))
    c['unique_id_constructed'] = leaf(unique_ids=tlv(0xa1, bits(b'\x01')))
    c['unique_ids_v1'] = cert(N_ROOT_V1, N_ROOT_V1, K_ROOT, K_ROOT, version=1,
                              unique_ids=uid1 + uid2)
    # Row 31: a critical subjectAltName beside a non-empty subject.
    c['leaf_san_critical'] = leaf(exts=replacing(2, san(('dns', 'example.com'),
                                                        ('dns', 'www.example.com'), critical=True)))
    # Row 36: a v3 certificate without extensions, and an empty Extensions SEQUENCE.
    c['v3_no_extensions'] = leaf(exts=[])
    c['extensions_empty'] = leaf(ext_block=ctx(3, seq()))
    # Row 37: data after the Extensions SEQUENCE, after an Extension's fields, and after the
    # structure inside an extension's OCTET STRING.
    c['extensions_trailing'] = leaf(ext_block=ctx(3, seq(*base) + null()))
    c['extension_entry_trailing'] = leaf(exts=replacing(2, seq(oid('2.5.29.17'), octets(seq(
        general_name('dns', 'example.com'))), null())))
    for label, index, value in [
            ('ku', 0, ext('2.5.29.15', bits(b'\x80', 7) + null(), True)),
            ('eku', 1, ext('2.5.29.37', seq(oid(EKU['serverAuth'])) + null())),
            ('san', 2, ext('2.5.29.17', seq(general_name('dns', 'example.com')) + null())),
            ('ski', 3, ext('2.5.29.14', octets(K_LEAF.key_id()) + null())),
            ('aki', 4, ext('2.5.29.35', seq(tlv(0x80, K_ICA.key_id())) + null()))]:
        c['ext_trailing_' + label] = leaf(exts=replacing(index, value))
    c['ext_trailing_bc'] = leaf(exts=[ext('2.5.29.19', seq() + null(), True)] + base)
    c['ext_trailing_aia'] = leaf(exts=base + [ext('1.3.6.1.5.5.7.1.1', seq(seq(
        oid('1.3.6.1.5.5.7.48.2'), general_name('uri', 'http://example.com/ca.der'))) + null())])
    c['ext_trailing_nc'] = nc_ca(ext('2.5.29.30', seq(ctx(0, subtrees([('dns', 'example.com')])))
                                     + null(), True))
    c['bc_unconsumed'] = ica([ext('2.5.29.19', seq(boolean(True), integer(0), null()), True),
                              ku('keyCertSign'), ski(K_ICA), aki(K_ROOT)])
    # Row 41: pathLenConstraint values.
    for label, value in [('255', integer(255)), ('256', integer(256)),
                         ('huge', raw_integer(b'\x01' + bytes(9))), ('negative', integer(-1))]:
        c['ica_pathlen_' + label] = ica([ext('2.5.29.19', seq(boolean(True), value), True),
                                         ku('keyCertSign'), ski(K_ICA), aki(K_ROOT)])
    # Rows 50, 51: anyExtendedKeyUsage beside serverAuth; a critical extKeyUsage.
    c['leaf_eku_server_any'] = leaf(exts=replacing(1, eku('serverAuth', 'any')))
    c['leaf_eku_critical'] = leaf(exts=replacing(1, eku('serverAuth', critical=True)))
    # Row 54: an anchor whose extKeyUsage names serverAuth.
    c['root_eku_server'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT) + [eku('serverAuth')])
    # Row 74: SHA-1 and MD5 signatures on a leaf and an intermediate. (MD5 is signed with
    # SHA-256: the algorithm is refused before any signature is checked.)
    c['leaf_ecdsa_sha1'] = leaf(alg='ecdsa1')
    c['ica_ecdsa_sha1'] = ica(ca_exts(K_ICA, K_ROOT), alg='ecdsa1')
    c['leaf_rsa_sha1'] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA), alg='rsa1')
    c['leaf_rsa_md5'] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA), alg='md5rsa',
                             sign_as='rsa256')
    # Row 75: the root's name and key, self-signed with ecdsa-with-SHA1.
    c['root_sha1'] = cert(N_ROOT, N_ROOT, K_ROOT, K_ROOT, ca_exts(K_ROOT), alg='ecdsa1')
    # Row 77: RSA moduli at and over 4096 bits (all-ones moduli: parsed, never used).
    for nbits in (4096, 4104, 8192):
        c['key_rsa%d' % nbits] = leaf(spki=rsa_spki((1 << nbits) - 1))
    # Row 83: NULL parameters where the algorithm has none; an rsaEncryption key without.
    c['sig_ecdsa_null_params'] = leaf(alg=seq(oid('1.2.840.10045.4.3.2'), null()),
                                      sign_as='ecdsa256')
    c['sig_ed25519_null_params'] = cert(N_LEAF, n_ed, K_ED_LEAF, K_ED_ROOT,
                                        leaf_exts(K_ED_ROOT, key=K_ED_LEAF),
                                        alg=seq(oid('1.3.101.112'), null()), sign_as='ed25519')
    numbers = K_RSA.private.public_key().public_numbers()
    c['key_rsa_no_null'] = leaf(spki=rsa_spki(numbers.n, numbers.e, params=False))
    # Row 85: RSASSA-PSS parameters: the SHA-1 default hash, another MGF1 hash, and hash
    # AlgorithmIdentifiers with NULL parameters.
    pss = '1.2.840.113549.1.1.10'
    for label, params in [('no_hash', pss_params(256, no_hash=True)),
                          ('mgf_mismatch', pss_params(256, mgf_hash=384)),
                          ('hash_null', pss_params(256, hash_null=True))]:
        c['leaf_pss_' + label] = cert(N_LEAF, n_rsa, K_LEAF, K_RSA, leaf_exts(K_RSA),
                                      alg=seq(oid(pss), params), sign_as='pss256')
    # Row 98: a NUL or a control character in a dNSName (the null-prefix attack).
    c['san_nul'] = leaf(exts=replacing(2, san(('dns', 'example.com\x00.evil.example'))))
    c['san_control'] = leaf(exts=replacing(2, san(('dns', 'exa\x07mple.com'))))
    # Row 112: an authorityKeyIdentifier that is not the issuer's subjectKeyIdentifier.
    c['leaf_aki_mismatch'] = leaf(exts=leaf_exts(K_OTHER))
    # Row 128: the empty dNSName constraint, excluded and permitted.
    c['nc_dns_empty_excluded'] = nc_ca(nc(excluded=[('dns', '')]))
    c['nc_dns_empty_permitted'] = nc_ca(nc(permitted=[('dns', '')]))
    c['ncleaf_ip_only'] = nc_leaf(o_vtr, ('ip', ip4('192.0.2.5')))
    # Row 130: a wildcard under a permitted subtree narrower than it.
    c['nc_dns_permitted_host'] = nc_ca(nc(permitted=[('dns', 'a.example.com')]))
    c['ncleaf_dns_a'] = nc_leaf(o_vtr, ('dns', 'a.example.com'))
    # Row 132: iPAddress constraint edge cases.
    c['nc_ip_host_bits'] = nc_ca(nc(permitted=[('ip', ip4('192.0.2.77') + ip4('255.255.255.0'))]))
    c['nc_ip_all'] = nc_ca(nc(permitted=[('ip', ip4('0.0.0.0') + ip4('0.0.0.0'))]))
    c['nc_ip_single'] = nc_ca(nc(permitted=[('ip', ip4('192.0.2.5') + ip4('255.255.255.255'))]))
    c['nc_ip_mapped_excluded'] = nc_ca(nc(excluded=[('ip', ip6('::ffff:192.0.2.0') +
                                                     ip6('ffff:ffff:ffff:ffff:ffff:ffff:ffff:ff00'))]))
    c['ncleaf_ip_6'] = nc_leaf(o_vtr, ('ip', ip4('192.0.2.6')))
    # Row 134: a multi-valued RDN {O=vtr, OU=x} as a permitted directoryName.
    o, ou, cn = (seq(oid(NAME_TYPES[t]), utf8(v)) for t, v in (('O', 'vtr'), ('OU', 'x'), ('CN', 'a')))
    c['nc_dn_multi_permitted'] = nc_ca(nc(permitted=[('dir', seq(set_(o, ou)))]))
    for label, subject in [('exact', seq(set_(o, ou), set_(cn))),
                           ('reordered', seq(set_(ou, o), set_(cn))),
                           ('extra', seq(set_(o, ou, cn))),
                           ('dupe', seq(set_(o, o), set_(cn)))]:
        c['ncleaf_dn_multi_' + label] = nc_leaf(subject, ('dns', 'a.example.com'))


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    certs = build()
    for n, der in certs.items():
        (out / (n + '.der')).write_bytes(der)
    # The example's and the benchmark's chain (examples/chain.hpp).
    lines = ['// The base chain of tools/x509-certs/generate.py (root, ica, leaf), generated by it.',
             '#pragma once', '', '#include <cstddef>', '#include <span>',
             '#include <vtr/x509/der.hpp>', '', 'namespace vtr::x509::example {', '',
             '// A time inside every certificate\'s validity: 2026-06-01T00:00:00Z.',
             'inline constexpr der::seconds now = der::days_from_civil(2026, 6, 1) * 86400;', '']
    for n in ('root', 'ica', 'leaf'):
        data = certs[n]
        lines.append('inline constexpr unsigned char %s_der[] = {' % n)
        for i in range(0, len(data), 16):
            lines.append('    ' + ', '.join('0x%02x' % b for b in data[i:i + 16]) + ',')
        lines.append('};')
    lines += ['',
              'inline std::span<const std::byte> root() { return std::as_bytes(std::span(root_der)); }',
              'inline std::span<const std::byte> intermediate() {',
              '  return std::as_bytes(std::span(ica_der));', '}',
              'inline std::span<const std::byte> leaf() { return std::as_bytes(std::span(leaf_der)); }',
              '', '} // namespace vtr::x509::example', '']
    (out / 'chain.hpp').write_text('\n'.join(lines))


if __name__ == '__main__':
    main()
