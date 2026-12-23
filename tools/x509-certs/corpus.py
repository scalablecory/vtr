#!/usr/bin/env python3
"""Builds the x509 fuzz targets' seed corpora from the generated test certificates.

Usage: corpus.py CERTS_DIR OUTDIR   (then copy OUTDIR/parse/* and OUTDIR/path/* into
libraries/security/x509/fuzz/corpus/parse and .../path)

parse: single certificates. path: x509_path_fuzz's input format (fuzz/path_fuzz.cpp): a
flags byte (anchor count in bits 0-1, accept-all verifier in bit 2), then certificates as
a 16-bit big-endian length and the DER, anchors first.
"""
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


if __name__ == '__main__':
    main()
