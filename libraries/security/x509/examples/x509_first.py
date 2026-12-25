"""Runs x509_first (the command given) on a server's certificate and the authority's above it,
for a day on which both are good and one on which they are not, and on the server's key."""
import pathlib
import ssl
import subprocess
import sys
import tempfile

CERTS = pathlib.Path(__file__).resolve().parents[1] / 'tests' / 'certs'
KEY = '-----BEGIN PRIVATE KEY-----\nnot a real one\n-----END PRIVATE KEY-----\n'

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    (folder / 'site.pem').write_text(''.join(
        ssl.DER_cert_to_PEM_cert((CERTS / file).read_bytes()) for file in ('leaf.der', 'ica.der')))
    (folder / 'site.key').write_text(KEY)
    for arguments in (['site.pem', '2026-12-24'], ['site.pem', '2029-06-02'], ['site.key']):
        done = subprocess.run(sys.argv[1:] + arguments, cwd=folder, capture_output=True,
                              text=True)
        print('$ x509_first', *arguments)
        print(done.stdout + done.stderr, end='')
