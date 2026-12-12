#!/usr/bin/env python3
"""Writes the M1 web application's test TLS credentials (M4): a P-256 root, an
intermediate CA it signed and a P-256 leaf for vtr.local the intermediate signed, valid
2026-01-01 to 2126-01-01, with pyca/cryptography. The server sends the leaf and the
intermediate (`chain`), so every composition serves a chain longer than one certificate
(review M4R-8); clients trust the root alone.

Usage: web_app_credentials.py [--throwaway] HEADER.hpp CA.pem

HEADER.hpp is examples/web-app/test_credentials.hpp, the credentials the test images and
the simulated twin are configured with (VTR_WEB_APP_TLS_CREDENTIALS); CA.pem is
examples/web-app/tests/test_ca.pem, the root the tests give curl. The keys are fixed
(derived from constants, as tls_certs.py does), so a regeneration changes only the
signatures and serial numbers. Test credentials: a deployment configures its own.

--throwaway: fresh random keys and `test_only = false`, for a build tree that has no
deployment credentials and asked for throwaway ones (VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS;
reviews M4R-7, M4RR-4): the build makes them so the shipped TLS image (web_app_uefi_tls)
can be built and booted; they live in the build tree only. The header defines
VTR_WEB_APP_TLS_CREDENTIALS_ARE_THROWAWAY, and credentials_check.hpp refuses it in a build
that did not ask.
"""
import datetime
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

START = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)
END = datetime.datetime(2126, 1, 1, tzinfo=datetime.timezone.utc)

key_root = ec.derive_private_key(0x5005, ec.SECP256R1())
key_mid = ec.derive_private_key(0x5505, ec.SECP256R1())
key_leaf = ec.derive_private_key(0x6006, ec.SECP256R1())


def name(cn):
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def usage(ca):
    return x509.KeyUsage(digital_signature=not ca, content_commitment=False,
                         key_encipherment=False, data_encipherment=False, key_agreement=False,
                         key_cert_sign=ca, crl_sign=ca, encipher_only=False, decipher_only=False)


def main():
    global key_root, key_mid, key_leaf
    args = sys.argv[1:]
    throwaway = args[:1] == ['--throwaway']
    if throwaway:
        args = args[1:]
        key_root, key_mid, key_leaf = (ec.generate_private_key(ec.SECP256R1()) for _ in range(3))
    root_pub = key_root.public_key()
    root = (x509.CertificateBuilder().subject_name(name('vtr web-app test root'))
            .issuer_name(name('vtr web-app test root')).public_key(root_pub)
            .serial_number(x509.random_serial_number())
            .not_valid_before(START).not_valid_after(END)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(root_pub), critical=False)
            .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
            .add_extension(usage(True), critical=True)
            .sign(key_root, hashes.SHA256()))
    mid_pub = key_mid.public_key()
    mid = (x509.CertificateBuilder().subject_name(name('vtr web-app test intermediate'))
           .issuer_name(root.subject).public_key(mid_pub)
           .serial_number(x509.random_serial_number())
           .not_valid_before(START).not_valid_after(END)
           .add_extension(x509.SubjectKeyIdentifier.from_public_key(mid_pub), critical=False)
           .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(root_pub),
                          critical=False)
           .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
           .add_extension(usage(True), critical=True)
           .sign(key_root, hashes.SHA256()))
    leaf_pub = key_leaf.public_key()
    leaf = (x509.CertificateBuilder().subject_name(name('vtr.local'))
            .issuer_name(mid.subject).public_key(leaf_pub)
            .serial_number(x509.random_serial_number())
            .not_valid_before(START).not_valid_after(END)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(leaf_pub), critical=False)
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(mid_pub),
                           critical=False)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
            .add_extension(usage(False), critical=True)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]),
                           critical=False)
            .add_extension(x509.SubjectAlternativeName([x509.DNSName('vtr.local')]),
                           critical=False)
            .sign(key_mid, hashes.SHA256()))

    def array(name_, data):
        body = ', '.join('0x%02x' % b for b in data)
        lines, line = [], '   '
        for item in body.split(', '):
            if len(line) + len(item) + 2 > 96:
                lines.append(line)
                line = '   '
            line += ' ' + item + ','
        lines.append(line)
        return ('inline constexpr std::uint8_t %s[] = {\n%s\n};\n'
                % (name_, '\n'.join(lines)))

    leaf_der = leaf.public_bytes(serialization.Encoding.DER)
    mid_der = mid.public_bytes(serialization.Encoding.DER)
    root_der = root.public_bytes(serialization.Encoding.DER)
    key = key_leaf.private_numbers().private_value.to_bytes(32, 'big')
    if throwaway:
        head = ('// Throwaway TLS credentials for the M1 web application\'s shipped TLS image, made\n'
                '// for this build tree by tools/crypto-vectors/web_app_credentials.py --throwaway\n'
                '// (fresh random keys; the root is ci_ca.pem beside this file). Not the public\n'
                '// test key, and not a deployment\'s: they exist so the shipped image can be built\n'
                '// and booted in CI.\n')
    else:
        head = ('// The M1 web application\'s TEST credentials (M4), written by\n'
                '// tools/crypto-vectors/web_app_credentials.py: a P-256 leaf for vtr.local, its\n'
                '// private key, the intermediate CA that signed it and the root that signed\n'
                '// that (tests/test_ca.pem), valid 2026-01-01 to 2126-01-01. The key is public:\n'
                '// never deploy it. A composition names its credentials header with\n'
                '// VTR_WEB_APP_TLS_CREDENTIALS; this one is the test images\' and the simulated\n'
                '// twin\'s.\n')
    with open(args[0], 'w') as f:
        f.write(head +
                '//\n'
                '// A credentials header defines, in web_app::credentials: `test_only` (true for\n'
                '// the public test credentials; a shipped build refuses a header that sets it,\n'
                '// credentials_check.hpp), `chain` (the certificates the server sends, DER, leaf\n'
                '// first, then its intermediates) and `key` (the leaf\'s P-256 private key, a\n'
                '// big-endian scalar).\n'
                '#pragma once\n\n#include <cstdint>\n#include <span>\n\n' +
                ('// Throwaway: a build takes them only when it asks by name\n'
                 '// (VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS, credentials_check.hpp).\n'
                 '#define VTR_WEB_APP_TLS_CREDENTIALS_ARE_THROWAWAY 1\n\n'
                 if throwaway else '') +
                'namespace web_app::credentials {\n\n'
                '// True for the public test credentials: only test builds may use them.\n'
                'inline constexpr bool test_only = %s;\n\n' % ('false' if throwaway else 'true'))
        f.write('// The leaf, for vtr.local (DER).\n')
        f.write(array('leaf', leaf_der))
        f.write('// The intermediate CA that signed the leaf (DER).\n')
        f.write(array('intermediate', mid_der))
        f.write('// The chain the server sends, leaf first.\n')
        f.write('inline constexpr std::span<const std::uint8_t> chain[] = {leaf, intermediate};\n')
        f.write('// The leaf\'s P-256 private key, a big-endian scalar.\n')
        f.write(array('key', key))
        f.write('// The root (DER), for clients of the tests.\n')
        f.write(array('root', root_der))
        f.write('\n} // namespace web_app::credentials\n')
    with open(args[1], 'wb') as f:
        f.write(root.public_bytes(serialization.Encoding.PEM))


if __name__ == '__main__':
    main()
