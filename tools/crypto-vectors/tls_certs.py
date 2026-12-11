#!/usr/bin/env python3
"""Writes the certificates and keys of the TLS state-machine tests
(libraries/security/tls/tests/vectors/certs.txt), with pyca/cryptography.

Usage: tls_certs.py OUT.txt

EC and Ed25519 keys are fixed (derived from constants), so their certificates' keys do
not change; RSA keys are fresh on each run, so a regeneration changes the RSA
certificates' bytes but not what they test. Every certificate is valid at the tests'
time, 2026-06-01T00:00:00Z (1780272000), unless its name says otherwise.

  root_p256          self-signed P-256 CA (the trust anchor)
  root_rsa           self-signed RSA-2048 CA
  ica_p384           P-384 intermediate under root_p256 (ecdsa-with-SHA256)
  leaf_p256          P-256 server.test (and *.wild.test, 127.0.0.1) under root_p256
  leaf_ed25519       Ed25519 server.test under root_p256
  leaf_p384          P-384 server.test under ica_p384 (ecdsa-with-SHA384)
  leaf_expired       P-256 server.test under root_p256, expired 2021
  leaf_other_host    P-256 other.test under root_p256
  leaf_rsa_signed    P-256 server.test under root_rsa (sha256WithRSAEncryption)
Private keys: key_p256 (leaf_p256, leaf_expired, leaf_other_host, leaf_rsa_signed),
key_ed25519 (the seed), key_p384 (leaf_p384), as big-endian scalars.
"""
import datetime
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID
import ipaddress

NOW = datetime.datetime(2026, 6, 1, tzinfo=datetime.timezone.utc)
START = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)
END = datetime.datetime(2027, 1, 1, tzinfo=datetime.timezone.utc)


def ec_key(curve, n):
    return ec.derive_private_key(n, curve)


key_root = ec_key(ec.SECP256R1(), 0x1001)
key_p256 = ec_key(ec.SECP256R1(), 0x2002)
key_ica = ec_key(ec.SECP384R1(), 0x3003)
key_p384 = ec_key(ec.SECP384R1(), 0x4004)
ed_seed = bytes(range(0x40, 0x60))
key_ed = ed25519.Ed25519PrivateKey.from_private_bytes(ed_seed)
key_rsa_root = rsa.generate_private_key(public_exponent=65537, key_size=2048)


def name(cn):
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def build(subject, issuer, pub, signer, hash_alg, ca, sans=None, start=START, end=END,
          issuer_pub=None):
    b = (x509.CertificateBuilder().subject_name(name(subject)).issuer_name(name(issuer))
         .public_key(pub).serial_number(x509.random_serial_number())
         .not_valid_before(start).not_valid_after(end))
    b = b.add_extension(x509.SubjectKeyIdentifier.from_public_key(pub), critical=False)
    b = b.add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(issuer_pub or pub),
                        critical=False)
    if ca:
        b = b.add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
        b = b.add_extension(x509.KeyUsage(digital_signature=False, content_commitment=False,
                                          key_encipherment=False, data_encipherment=False,
                                          key_agreement=False, key_cert_sign=True,
                                          crl_sign=True, encipher_only=False,
                                          decipher_only=False), critical=True)
    else:
        b = b.add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        b = b.add_extension(x509.KeyUsage(digital_signature=True, content_commitment=False,
                                          key_encipherment=False, data_encipherment=False,
                                          key_agreement=False, key_cert_sign=False,
                                          crl_sign=False, encipher_only=False,
                                          decipher_only=False), critical=True)
        b = b.add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]),
                            critical=False)
        if sans is not None:
            b = b.add_extension(x509.SubjectAlternativeName(sans), critical=False)
    return b.sign(signer, hash_alg).public_bytes(serialization.Encoding.DER)


def main():
    out = {}
    root_pub = key_root.public_key()
    out['root_p256'] = build('vtr test root', 'vtr test root', root_pub, key_root,
                             hashes.SHA256(), True)
    rsa_pub = key_rsa_root.public_key()
    out['root_rsa'] = build('vtr rsa root', 'vtr rsa root', rsa_pub, key_rsa_root,
                            hashes.SHA256(), True)
    out['ica_p384'] = build('vtr test ica', 'vtr test root', key_ica.public_key(), key_root,
                            hashes.SHA256(), True, issuer_pub=root_pub)
    server = [x509.DNSName('server.test'), x509.DNSName('*.wild.test'),
              x509.IPAddress(ipaddress.ip_address('127.0.0.1'))]
    out['leaf_p256'] = build('server.test', 'vtr test root', key_p256.public_key(), key_root,
                             hashes.SHA256(), False, server, issuer_pub=root_pub)
    out['leaf_ed25519'] = build('server.test', 'vtr test root', key_ed.public_key(), key_root,
                                hashes.SHA256(), False, [x509.DNSName('server.test')],
                                issuer_pub=root_pub)
    out['leaf_p384'] = build('server.test', 'vtr test ica', key_p384.public_key(), key_ica,
                             hashes.SHA384(), False, [x509.DNSName('server.test')],
                             issuer_pub=key_ica.public_key())
    out['leaf_expired'] = build('server.test', 'vtr test root', key_p256.public_key(),
                                key_root, hashes.SHA256(), False,
                                [x509.DNSName('server.test')],
                                start=datetime.datetime(2020, 1, 1, tzinfo=datetime.timezone.utc),
                                end=datetime.datetime(2021, 1, 1, tzinfo=datetime.timezone.utc),
                                issuer_pub=root_pub)
    out['leaf_other_host'] = build('other.test', 'vtr test root', key_p256.public_key(),
                                   key_root, hashes.SHA256(), False,
                                   [x509.DNSName('other.test')], issuer_pub=root_pub)
    out['leaf_rsa_signed'] = build('server.test', 'vtr rsa root', key_p256.public_key(),
                                   key_rsa_root, hashes.SHA256(), False,
                                   [x509.DNSName('server.test')], issuer_pub=rsa_pub)
    out['key_p256'] = key_p256.private_numbers().private_value.to_bytes(32, 'big')
    out['key_p384'] = key_p384.private_numbers().private_value.to_bytes(48, 'big')
    out['key_ed25519'] = ed_seed
    with open(sys.argv[1], 'w') as f:
        f.write('# Certificates and keys of the TLS state-machine tests, written by\n'
                '# tools/crypto-vectors/tls_certs.py. Values are hex. Valid at 2026-06-01.\n\n')
        f.write('[section = certs]\n\n')
        for k, v in out.items():
            f.write('%s = %s\n' % (k, v.hex()))
        f.write('\n')


if __name__ == '__main__':
    main()
