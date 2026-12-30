"""Asks for the next bus with a curl that knows HTTP/3: the first time over TCP, whose answer tells
of HTTP/3, the second time over that, and once over HTTP/3 alone.

That curl is $VTR_CURL_H3, or the one that tools/interop/fetch-curl-h3.sh builds. Without it the
test is skipped."""
import os
import pathlib
import subprocess
import sys
import tempfile

import session

NAME = 'bus.example.org'
CURL = os.environ.get('VTR_CURL_H3') or os.path.expanduser('~/.local/opt/curl-8.24.0/bin/curl')
ASK = ('curl --cacert root.pem --resolve ' + NAME + ':8080:10.0.0.7 %s https://' + NAME +
       ":8080/stops/1 -w ' over HTTP/%%{http_version}\\n'")

if not os.path.exists(CURL) or 'HTTP3' not in subprocess.run(
        [CURL, '--version'], capture_output=True, text=True, timeout=20).stdout:
    print('SKIP: no curl with HTTP/3 (VTR_CURL_H3, or tools/interop/fetch-curl-h3.sh)')
    sys.exit(77)
session.enter('10.0.0.7')
with tempfile.TemporaryDirectory() as here:
    os.chdir(here)
    pathlib.Path('programs').mkdir()
    pathlib.Path('programs/curl').symlink_to(os.path.abspath(CURL))
    os.environ['PATH'] = here + '/programs:' + os.environ['PATH']
    session.sign('root', 'Example root', None, session.AUTHORITY)
    session.sign('middle', 'Example authority', 'root', session.AUTHORITY)
    session.sign('own', NAME, 'middle', 'subjectAltName=DNS:' + NAME + '\n')
    pathlib.Path('fullchain.pem').write_text(pathlib.Path('own.pem').read_text() +
                                             pathlib.Path('middle.pem').read_text())
    os.rename('own.key', 'privkey.pem')

    stop = session.start(NAME, 'fullchain.pem', 'privkey.pem')
    session.type_line(ASK % '--alt-svc seen')
    session.type_line(ASK % '--alt-svc seen')
    session.type_line(ASK % '--http3-only')
    session.ctrl_c(stop)
