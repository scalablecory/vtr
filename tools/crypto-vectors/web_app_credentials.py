#!/usr/bin/env python3
"""Writes the M1 web application's test TLS credentials (M4): a P-256 root and a P-256
leaf for vtr.local it signed, valid 2026-01-01 to 2126-01-01, with pyca/cryptography.

Usage: web_app_credentials.py HEADER.hpp CA.pem

HEADER.hpp is examples/web-app/test_credentials.hpp, the credentials the test images and
the simulated twin are configured with (VTR_WEB_APP_TLS_CREDENTIALS); CA.pem is
examples/web-app/tests/test_ca.pem, the root the tests give curl. The keys are fixed
(derived from constants, as tls_certs.py does), so a regeneration changes only the
signatures and serial numbers. Test credentials: a deployment configures its own.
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
key_leaf = ec.derive_private_key(0x6006, ec.SECP256R1())


def name(cn):
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def usage(ca):
    return x509.KeyUsage(digital_signature=not ca, content_commitment=False,
                         key_encipherment=False, data_encipherment=False, key_agreement=False,
                         key_cert_sign=ca, crl_sign=ca, encipher_only=False, decipher_only=False)


def main():
    root_pub = key_root.public_key()
    root = (x509.CertificateBuilder().subject_name(name('vtr web-app test root'))
            .issuer_name(name('vtr web-app test root')).public_key(root_pub)
            .serial_number(x509.random_serial_number())
            .not_valid_before(START).not_valid_after(END)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(root_pub), critical=False)
            .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
            .add_extension(usage(True), critical=True)
            .sign(key_root, hashes.SHA256()))
    leaf_pub = key_leaf.public_key()
    leaf = (x509.CertificateBuilder().subject_name(name('vtr.local'))
            .issuer_name(root.subject).public_key(leaf_pub)
            .serial_number(x509.random_serial_number())
            .not_valid_before(START).not_valid_after(END)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(leaf_pub), critical=False)
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(root_pub),
                           critical=False)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
            .add_extension(usage(False), critical=True)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]),
                           critical=False)
            .add_extension(x509.SubjectAlternativeName([x509.DNSName('vtr.local')]),
                           critical=False)
            .sign(key_root, hashes.SHA256()))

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
    root_der = root.public_bytes(serialization.Encoding.DER)
    key = key_leaf.private_numbers().private_value.to_bytes(32, 'big')
    with open(sys.argv[1], 'w') as f:
        f.write('// The M1 web application\'s TEST credentials (M4), written by\n'
                '// tools/crypto-vectors/web_app_credentials.py: a P-256 leaf for vtr.local, its\n'
                '// private key, and the root that signed it (tests/test_ca.pem), valid\n'
                '// 2026-01-01 to 2126-01-01. The key is public: never deploy it. A composition\n'
                '// names its credentials header with VTR_WEB_APP_TLS_CREDENTIALS; this one is\n'
                '// the test images\' and the simulated twin\'s.\n'
                '#pragma once\n\n#include <cstdint>\n\nnamespace web_app::credentials {\n\n')
        f.write('// The chain, leaf first: one certificate (DER).\n')
        f.write(array('leaf', leaf_der))
        f.write('// The leaf\'s P-256 private key, a big-endian scalar.\n')
        f.write(array('key', key))
        f.write('// The root (DER), for clients of the tests.\n')
        f.write(array('root', root_der))
        f.write('\n} // namespace web_app::credentials\n')
    with open(sys.argv[2], 'wb') as f:
        f.write(root.public_bytes(serialization.Encoding.PEM))


if __name__ == '__main__':
    main()
