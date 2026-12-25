#!/usr/bin/env python3
"""Makes what x509-crypto's signed_by is tested with: certificates for keys of each kind and for
each purpose, and signatures under one bill, all by the openssl command (3.0 or newer).

Usage: documents.py OUTDIR   (libraries/security/x509-crypto/tests/documents)

OUTDIR gets bill.txt; for each kind of key KIND.pem and KIND.sig, the certificate and what
`openssl dgst -sha256 -sign` makes of the bill (for P-384 with -sha384, for Ed25519 with
`openssl pkeyutl -rawin`); and p256_PURPOSE.pem, more certificates for the P-256 key. The
private keys are new on each run and are not kept.
"""
import pathlib
import subprocess
import sys
import tempfile

BILL = b'To Ann Miller, bill 17 of 2026-12-24: a new tap, 80 euros\n'

KEYS = {
    'p256': ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256'],
    'p384': ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-384'],
    'ed25519': ['-algorithm', 'ED25519'],
    'rsa': ['-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048'],
}

DOCUMENTS = '1.3.6.1.5.5.7.3.36'  # id-kp-documentSigning (RFC 9336)

# The lists that a certificate carries: of uses of its key, and of purposes.
PURPOSES = {
    'documents': ['extendedKeyUsage=' + DOCUMENTS],
    'documents_critical': ['extendedKeyUsage=critical,' + DOCUMENTS],
    'documents_last': ['extendedKeyUsage=serverAuth,clientAuth,' + DOCUMENTS],
    'any': ['extendedKeyUsage=anyExtendedKeyUsage'],
    'server': ['extendedKeyUsage=serverAuth'],
    'server_signs': ['keyUsage=digitalSignature', 'extendedKeyUsage=serverAuth'],
    'signs': ['keyUsage=critical,digitalSignature'],
    'non_repudiation': ['keyUsage=nonRepudiation'],
    'encrypts': ['keyUsage=keyEncipherment'],
    'encrypts_documents': ['keyUsage=keyEncipherment', 'extendedKeyUsage=' + DOCUMENTS],
}


def openssl(*arguments):
    subprocess.run(['openssl', *map(str, arguments)], check=True, capture_output=True)


def certificate(key, out, extensions):
    arguments = ['req', '-x509', '-key', key, '-subj', '/CN=plumber.example', '-days', '36500',
                 '-config', '/dev/null', '-out', out]
    for extension in extensions:
        arguments += ['-addext', extension]
    openssl(*arguments)


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    (out / 'bill.txt').write_bytes(BILL)
    with tempfile.TemporaryDirectory() as folder:
        for kind, how in KEYS.items():
            key = pathlib.Path(folder, kind + '.key')
            openssl('genpkey', *how, '-out', key)
            certificate(key, out / (kind + '.pem'), [])
            if kind == 'ed25519':
                openssl('pkeyutl', '-sign', '-rawin', '-inkey', key, '-in', out / 'bill.txt',
                        '-out', out / (kind + '.sig'))
            else:
                openssl('dgst', '-sha384' if kind == 'p384' else '-sha256', '-sign', key,
                        '-out', out / (kind + '.sig'), out / 'bill.txt')
        for name, extensions in PURPOSES.items():
            certificate(pathlib.Path(folder, 'p256.key'), out / ('p256_%s.pem' % name),
                        extensions)


if __name__ == '__main__':
    main()
