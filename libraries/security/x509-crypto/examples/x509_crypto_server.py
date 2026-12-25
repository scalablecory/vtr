"""Runs x509_crypto_server (the command given) on a certificate that no system knows, as
`openssl s_client -showcerts` prints it, for its own name and for another. The certificate is
a test of x509's and good until 2050. It needs the system's list of authorities."""
import pathlib
import ssl
import subprocess
import sys
import tempfile

CERTS = pathlib.Path(__file__).resolve().parents[2] / 'x509' / 'tests' / 'certs'
LEAF = ssl.DER_cert_to_PEM_cert((CERTS / 'time_generalized_2050.der').read_bytes())

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    (folder / 'chain.pem').write_text(f'CONNECTED(00000003)\n---\nCertificate chain\n 0 s:\n'
                                      f'{LEAF}---\nDONE\n')
    for host in ('www.example.com', 'www.example.org'):
        done = subprocess.run(sys.argv[1:] + [host, 'chain.pem'], cwd=folder,
                              capture_output=True, text=True)
        print('$ x509_crypto_server', host, 'chain.pem')
        print(done.stdout + done.stderr, end='')
