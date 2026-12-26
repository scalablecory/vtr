#!/usr/bin/env python3
"""Certificates of authorities whose RSA key is too small, for x509 and tls-connect.

Usage: small_keys.py OUTDIR   (then copy OUTDIR/*.der into libraries/security/x509/tests/certs,
and OUTDIR/small_keys.hpp into libraries/security/tls-connect/tests)

A root of 1024 bits with an intermediate under it, and an intermediate of 1024 bits with a
server under it: for x509's tests, whose root, ica and leaf they stand beside. The header has
the same for `server.test`, with the key of tls::testing::test_credentials, each once with 1024
bits and once with 2048: only the size decides between those two. The RSA keys are fresh on each
run, so all of the output is copied together. generate.py has the encoder and the fixed keys.
"""
import base64
import pathlib
import sys

from generate import (K_ICA, K_LEAF, K_ROOT, K_RSA, K_RSA1024, N_ICA, N_LEAF, N_ROOT, ca_exts,
                      cert, ec_key, leaf_exts, name, san)


def for_x509():
    n_small = name(('CN', 'vtr test root rsa1024'))
    return {
        'root_rsa1024': cert(n_small, n_small, K_RSA1024, K_RSA1024, ca_exts(K_RSA1024),
                             alg='rsa256'),
        'ica_under_rsa1024': cert(N_ICA, n_small, K_ICA, K_RSA1024, ca_exts(K_ICA, K_RSA1024),
                                  alg='rsa256'),
        'ica_rsa1024': cert(N_ICA, N_ROOT, K_RSA1024, K_ROOT, ca_exts(K_RSA1024, K_ROOT)),
        'leaf_under_rsa1024': cert(N_LEAF, N_ICA, K_LEAF, K_RSA1024, leaf_exts(K_RSA1024),
                                   alg='rsa256'),
    }


def for_tls():
    """The authority `rsa` stands under `top` as an intermediate, and by itself as a root."""
    n_top, n_rsa = name(('CN', 'vtr test top')), name(('CN', 'vtr test rsa'))
    k_server = ec_key(0x2002)
    certs = {'top': cert(n_top, n_top, K_ROOT, K_ROOT, ca_exts(K_ROOT))}
    for size, key in (('2048', K_RSA), ('1024', K_RSA1024)):
        certs['root_' + size] = cert(n_rsa, n_rsa, key, key, ca_exts(key), alg='rsa256')
        certs['middle_' + size] = cert(n_rsa, n_top, key, K_ROOT, ca_exts(key, K_ROOT))
        certs['server_' + size] = cert(
            N_LEAF, n_rsa, k_server, key,
            leaf_exts(key, key=k_server, names=san(('dns', 'server.test'))), alg='rsa256')
    return certs


def header(certs):
    lines = ['// An authority with an RSA key of 2048 bits and one of 1024, each as a root and as',
             '// an intermediate under `top`, and what each signed for server.test, whose key is',
             '// that of tls::testing::test_credentials. Good from 2025 to the end of 2029.',
             '// Made by tools/x509-certs/small_keys.py.',
             '#pragma once', '', 'namespace small_keys {', '']
    for label, der in certs.items():
        text = base64.b64encode(der).decode()
        lines.append('inline constexpr char %s[] = R"(-----BEGIN CERTIFICATE-----' % label)
        lines += [text[i:i + 64] for i in range(0, len(text), 64)]
        lines += ['-----END CERTIFICATE-----', ')";']
    return '\n'.join(lines + ['', '} // namespace small_keys', ''])


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for label, der in for_x509().items():
        (out / (label + '.der')).write_bytes(der)
    (out / 'small_keys.hpp').write_text(header(for_tls()))


if __name__ == '__main__':
    main()
