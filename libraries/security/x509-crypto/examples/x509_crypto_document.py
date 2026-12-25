"""Runs x509_crypto_document (the command given) on a bill that OpenSSL signed
(tools/x509-certs/documents.py), on the same one with a digit more, with a certificate that is
for a web server, and with one that is not there."""
import pathlib
import shutil
import subprocess
import sys
import tempfile

DOCUMENTS = pathlib.Path(__file__).resolve().parents[1] / 'tests' / 'documents'

with tempfile.TemporaryDirectory() as name:
    folder = pathlib.Path(name)
    for source, copy in (('p256.pem', 'plumber.pem'), ('p256_server.pem', 'webserver.pem'),
                         ('bill.txt', 'bill.txt'), ('p256.sig', 'bill.sig')):
        shutil.copy(DOCUMENTS / source, folder / copy)
    bill = (folder / 'bill.txt').read_bytes()
    (folder / 'more.txt').write_bytes(bill.replace(b'80 euros', b'800 euros'))
    print('$ cat bill.txt\n' + bill.decode(), end='')
    for arguments in (['plumber.pem', 'bill.txt', 'bill.sig'],
                      ['plumber.pem', 'more.txt', 'bill.sig'],
                      ['webserver.pem', 'bill.txt', 'bill.sig'],
                      ['plumber.old', 'bill.txt', 'bill.sig']):
        done = subprocess.run(sys.argv[1:] + arguments, cwd=folder, capture_output=True,
                              text=True)
        print('$ x509_crypto_document', *arguments)
        print(done.stdout + done.stderr, end='')
