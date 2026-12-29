"""Asks the lamp over https with a certificate that openssl signed, as an authority would: a root,
one that it signed, and the server's below that. Then the files with which it does not start."""
import os
import pathlib
import subprocess
import tempfile

import session

NAME = 'lamp.example.org'


def openssl(*args):
    subprocess.run(['openssl', *args], check=True, capture_output=True, timeout=20)


def make_key(name):
    openssl('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', name)
    os.chmod(name, 0o600)


def sign(name, subject, by, extensions):
    """NAME.pem for NAME.key, signed by BY's key, or by its own."""
    pathlib.Path('extensions').write_text(extensions)
    make_key(name + '.key')
    openssl('req', '-new', '-key', name + '.key', '-subj', '/CN=' + subject, '-out', 'request')
    signer = ['-CA', by + '.pem', '-CAkey', by + '.key'] if by else ['-signkey', name + '.key']
    openssl('x509', '-req', '-in', 'request', '-days', '90', '-extfile', 'extensions', *signer,
            '-set_serial', str(len(name)), '-out', name + '.pem')


session.enter('10.0.0.7')
with tempfile.TemporaryDirectory() as here:
    os.chdir(here)
    AUTHORITY = 'basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n'
    sign('root', 'Example root', None, AUTHORITY)
    sign('middle', 'Example authority', 'root', AUTHORITY)
    sign('own', NAME, 'middle', 'subjectAltName=DNS:' + NAME + '\n')
    pathlib.Path('fullchain.pem').write_text(pathlib.Path('own.pem').read_text() +
                                             pathlib.Path('middle.pem').read_text())
    os.rename('own.key', 'privkey.pem')
    make_key('old.pem')

    lamp = session.start(NAME, 'fullchain.pem', 'privkey.pem')
    session.type_line('curl --cacert root.pem --resolve ' + NAME + ':8080:10.0.0.7 https://' +
                      NAME + ':8080/porch')
    session.ctrl_c(lamp)
    session.type_line('./porch_lamp_signed ' + NAME + ' fullchain.pem old.pem')
    session.type_line('chmod 644 privkey.pem')
    session.type_line('./porch_lamp_signed ' + NAME + ' fullchain.pem privkey.pem')
