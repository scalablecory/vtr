"""Asks the lamp over https with a certificate that openssl signed, as an authority would: a root,
one that it signed, and the server's below that. copy_certificate.sh brings its files from a folder
that looks like certbot's. Then the files with which it does not start."""
import os
import pathlib
import pwd
import subprocess
import tempfile

import session

NAME = 'lamp.example.org'
SCRIPT = pathlib.Path(__file__).resolve().parent / 'copy_certificate.sh'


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


def copy_as_certbot_does():
    """The files of certbot/live/NAME, copied into this folder by the guide's script, whose names
    are changed as a reader changes them. A systemctl of our own notes what it is told."""
    text = SCRIPT.read_text()
    user = pwd.getpwuid(os.getuid()).pw_name
    for old, new in (('user=lamp ', 'user=%s ' % user),
                     ('folder=/etc/lamp ', 'folder="%s" ' % os.getcwd())):
        assert text.count(old) == 1, old
        text = text.replace(old, new)
    pathlib.Path('programs').mkdir()
    for name, lines in (('hook', text), ('systemctl', '#!/bin/sh\necho "$*" >> told\n')):
        pathlib.Path('programs', name).write_text(lines)
        os.chmod('programs/' + name, 0o755)
    path = os.getcwd() + '/programs:' + os.environ['PATH']
    for renewed in ('other.example.org', NAME):
        subprocess.run(['programs/hook'], check=True, timeout=20, env=dict(
            os.environ, PATH=path, RENEWED_LINEAGE=os.getcwd() + '/certbot/live/' + renewed))
    assert pathlib.Path('told').read_text() == 'restart lamp\n'
    for name in ('fullchain.pem', 'privkey.pem'):
        kept = os.lstat(name)
        assert oct(kept.st_mode) == '0o100600', (name, oct(kept.st_mode))


session.enter('10.0.0.7')
with tempfile.TemporaryDirectory() as here:
    os.chdir(here)
    AUTHORITY = 'basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n'
    sign('root', 'Example root', None, AUTHORITY)
    sign('middle', 'Example authority', 'root', AUTHORITY)
    sign('own', NAME, 'middle', 'subjectAltName=DNS:' + NAME + '\n')
    archive, live = (pathlib.Path('certbot', each, NAME) for each in ('archive', 'live'))
    archive.mkdir(parents=True)
    live.mkdir(parents=True)
    (archive / 'fullchain1.pem').write_text(pathlib.Path('own.pem').read_text() +
                                            pathlib.Path('middle.pem').read_text())
    os.rename('own.key', archive / 'privkey1.pem')
    for name in ('fullchain', 'privkey'):
        (live / (name + '.pem')).symlink_to('../../archive/%s/%s1.pem' % (NAME, name))
    copy_as_certbot_does()
    make_key('old.pem')

    lamp = session.start(NAME, 'fullchain.pem', 'privkey.pem')
    session.type_line('curl --cacert root.pem --resolve ' + NAME + ':8080:10.0.0.7 https://' +
                      NAME + ':8080/porch')
    session.ctrl_c(lamp)
    session.type_line('./porch_lamp_signed ' + NAME + ' fullchain.pem old.pem')
    session.type_line('chmod 644 privkey.pem')
    session.type_line('./porch_lamp_signed ' + NAME + ' fullchain.pem privkey.pem')
