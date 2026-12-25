#!/usr/bin/env python3
"""Builds the x509 fuzz targets' seed corpora from the generated test certificates.

Usage: corpus.py CERTS_DIR OUTDIR   (libraries/security/x509/tests/certs and
.../fuzz/corpus: files of other names there stay)

parse: single certificates. path: x509_path_fuzz's input format (fuzz/path_fuzz.cpp): a
flags byte (anchor count in bits 0-1, accept-all verifier in bit 2), then certificates as
a 16-bit big-endian length and the DER, anchors first. pem: files for read_pem.
"""
import base64
import pathlib
import sys

PATH_SEEDS = [
    (1 | 4, ['root', 'leaf', 'ica']),
    (1, ['root', 'leaf', 'ica']),
    (1 | 4, ['root', 'leaf2', 'ica', 'ica2']),
    (2 | 4, ['root384', 'root', 'leaf', 'root384', 'ica_expired', 'ica']),
    (1 | 4, ['root', 'leaf_under_loop', 'loop0', 'loop1', 'loop2']),
    (1 | 4, ['root', 'ncleaf_ok', 'nc_dns_permitted']),
    (1 | 4, ['root', 'nc_sub_leaf', 'nc_sub_ica_outside', 'nc_dns_permitted']),
    (1 | 4, ['root_v1', 'leaf', 'ica_under_v1_root']),
    (1 | 4, ['self_signed_leaf', 'self_signed_leaf']),
    (1 | 4, ['root_pathlen0', 'leaf3', 'ica_self_issued', 'ica']),
    (1 | 4, ['root_rsa', 'leaf_pss256']),
    (0 | 4, ['leaf', 'ica']),
    # The X.509 survey's cases (research/protocols/compliance/surveys/x509.md).
    (1 | 4, ['root_sha1', 'leaf', 'ica']),
    (1 | 4, ['root', 'ncleaf_dn_multi_dupe', 'nc_dn_multi_permitted']),
    (1 | 4, ['root', 'ncleaf_ip_only', 'nc_ip_host_bits']),
    (2 | 4, ['leaf', 'root', 'leaf', 'ica']),
]

PARSE_SEEDS = ['root', 'ica', 'leaf', 'leaf_rsa256', 'leaf_pss256', 'leaf_ed25519', 'root_v1',
               'ncleaf_ok', 'nc_ip_permitted', 'nc_dn_permitted', 'leaf_wildcards', 'root384',
               'aia_ok', 'time_generalized_2050', 'key_rsa1024', 'key_explicit_curve',
               'root_rsa', 'nc_email_excluded', 'leaf_email_uri_only', 'serial_20_octets',
               # The X.509 survey's cases.
               'ext_critical_false', 'signature_unused_bits', 'name_empty_rdn',
               'name_atv_short', 'name_utf8_ok', 'name_utf8_overlong', 'name_bmp_surrogate',
               'name_universal_ok', 'name_printable_bad', 'version_huge', 'unique_ids_v3',
               'unique_id_bad_bits', 'extensions_empty', 'extensions_trailing',
               'ext_trailing_san', 'ica_pathlen_huge', 'leaf_ecdsa_sha1', 'key_rsa8192',
               'sig_ecdsa_null_params', 'leaf_pss_hash_null', 'leaf_pss_no_hash', 'san_nul',
               'nc_dns_empty_excluded', 'nc_dn_multi_permitted', 'ncleaf_dn_multi_dupe']


def pem(der, eol='\n', label='CERTIFICATE'):
    text = base64.b64encode(der).decode()
    lines = [text[i:i + 64] for i in range(0, len(text), 64)]
    return eol.join(['-----BEGIN %s-----' % label, *lines, '-----END %s-----' % label, ''])


def pem_seeds(der):
    """Files as people have them: the name says what is special about each."""
    leaf, ica = pem(der('leaf')), pem(der('ica'))
    key = pem(b'\x30\x03\x02\x01\x00', label='PRIVATE KEY')
    return {
        'chain': leaf + ica + pem(der('root')),
        'crlf': pem(der('leaf'), '\r\n'),
        'cr': pem(der('leaf'), '\r'),
        's_client': 'depth=1 CN = An Authority\n---\n' + leaf + '---\nSSL-Session:\n',
        'key_and_certificate': key + leaf,
        'key': key,
        'locked_key': pem(b'\x30\x00', label='ENCRYPTED PRIVATE KEY'),
        'locked_old_key': key.replace('PRIVATE KEY-----\n',
                                      'RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\n\n', 1),
        'request': pem(b'\x30\x00', label='CERTIFICATE REQUEST'),
        'cut_off': leaf + ica[:300],
        'end_only': ica[300:] + leaf,
        'damaged': leaf.replace('MII', 'M*I') + ica,
        'short_dashes': leaf.replace('CATE-----\n', 'CATE----\n', 1) + ica,
        'not_accepted': pem(der('ica_unknown_critical')) + ica,
        'byte_order_mark': '\ufeff' + leaf,
        'utf16': leaf[:200].encode('utf-16'),
        # The fuzz target's first byte is the form it writes the rest in, as DER.
        'der_one_a_line': b'\x00' + der('leaf_ed25519'),
        'der_crlf': b'\xfd' + der('leaf'),
    }


def main():
    certs = pathlib.Path(sys.argv[1])
    out = pathlib.Path(sys.argv[2])

    def der(n):
        return (certs / (n + '.der')).read_bytes()

    (out / 'path').mkdir(parents=True, exist_ok=True)
    (out / 'parse').mkdir(parents=True, exist_ok=True)
    for i, (flags, names) in enumerate(PATH_SEEDS):
        body = b''.join(len(der(n)).to_bytes(2, 'big') + der(n) for n in names)
        (out / 'path' / ('seed%02d' % i)).write_bytes(bytes([flags]) + body)
    for i, n in enumerate(PARSE_SEEDS):
        (out / 'parse' / ('seed%02d' % i)).write_bytes(der(n))
    (out / 'pem').mkdir(parents=True, exist_ok=True)
    for name, text in pem_seeds(der).items():
        data = text if isinstance(text, bytes) else text.encode()
        (out / 'pem' / name).write_bytes(data)


if __name__ == '__main__':
    main()
