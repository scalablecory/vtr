"""Runs x509_first (the command given) on a certificate of the library's tests, for a day on
which it is good and one on which it is not, and on a text file."""
import pathlib
import shutil
import subprocess
import sys
import tempfile

CERTS = pathlib.Path(__file__).resolve().parents[1] / 'tests' / 'certs'

with tempfile.TemporaryDirectory() as folder:
    shutil.copy(CERTS / 'leaf.der', folder)
    pathlib.Path(folder, 'leaf.pem').write_text('-----BEGIN CERTIFICATE-----\nMIIB\n')
    for arguments in (['leaf.der', '2026-12-24'], ['leaf.der', '2030-01-01'], ['leaf.pem']):
        done = subprocess.run(sys.argv[1:] + arguments, cwd=folder, capture_output=True,
                              text=True)
        print('$ x509_first', *arguments)
        print(done.stdout + done.stderr, end='')
