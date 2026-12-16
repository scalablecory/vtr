#!/usr/bin/env python3
"""Interoperability of the HTTP/2 server (cleartext, prior knowledge, on io_uring sockets)
with independent implementations: h2spec 2.6.0 (every test of its http2 and hpack suites)
and curl built with nghttp2 (--http2-prior-knowledge). Decision 0048 pins the h2spec binary
by SHA-256: another binary is refused, an absent one skipped (exit 77, never a pass). The
server is http2_hello (a buffered handler: http2_interop) or http2_stream_hello (a
streaming handler, each body read as its DATA arrives: http2_stream_interop); both answer
alike.

usage: interop_test.py SERVER"""
import hashlib
import os
import re
import shutil
import subprocess
import sys

H2SPEC = os.path.expanduser('~/.local/opt/h2spec-2.6.0/h2spec')
H2SPEC_SHA256 = 'ac679b916bcd46c52314b17c8903d8dffebf0f2357586d272731f6d8bfd5e9f7'
SKIP = 77

exe = sys.argv[1]
skipped = []
srv = subprocess.Popen([exe], stdout=subprocess.PIPE, text=True)
try:
    port = int(srv.stdout.readline())
    base = 'http://127.0.0.1:%d' % port

    # curl with nghttp2: GET, a POST body, several requests multiplexed on one connection.
    curl = shutil.which('curl')
    has_h2 = curl and 'HTTP2' in subprocess.run([curl, '-V'], capture_output=True,
                                                 text=True).stdout
    if has_h2:
        def get(*args):
            return subprocess.run([curl, '-sS', '--http2-prior-knowledge', '--max-time', '5',
                                   *args], capture_output=True, text=True, check=True)
        out = get(base + '/curl').stdout
        assert out == 'hello from vtr over h2: GET /curl body 0\n', out
        out = get('--data-binary', 'x' * 5000, base + '/up').stdout
        assert out == 'hello from vtr over h2: POST /up body 5000\n', out
        v = get('-v', base + '/a', base + '/b', base + '/c')
        assert v.stdout.count('hello from vtr over h2') == 3, v.stdout
        assert '< HTTP/2 200' in v.stderr, v.stderr
        assert v.stderr.count('Connected to') == 1, v.stderr  # one connection
        # A body over the limit: 413, and the connection goes on.
        v = get('-o', '/dev/null', '-w', '%{http_code}', '--data-binary', 'y' * 20000,
                base + '/big')
        assert v.stdout == '413', v.stdout
        print('curl: ok')
    else:
        skipped.append('curl with HTTP2 support is not installed')

    if os.path.exists(H2SPEC):
        with open(H2SPEC, 'rb') as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        if digest != H2SPEC_SHA256:
            print('h2spec at %s is not the pinned 2.6.0 binary (sha256 %s)' % (H2SPEC, digest))
            sys.exit(1)
        r = subprocess.run([H2SPEC, '-h', '127.0.0.1', '-p', str(port), '-o', '2'],
                           capture_output=True, text=True, timeout=240)
        m = re.search(r'(\d+) tests, (\d+) passed, (\d+) skipped, (\d+) failed', r.stdout)
        assert m, r.stdout[-2000:]
        total, passed, skip, failed = map(int, m.groups())
        print('h2spec: %d tests, %d passed, %d skipped, %d failed' % (total, passed, skip, failed))
        if failed or skip or passed != total:
            print(r.stdout[r.stdout.find('Failures:'):][:4000])
            sys.exit(1)
        assert total >= 146, total
    else:
        skipped.append('h2spec 2.6.0 is not installed in %s (decision 0048)' % H2SPEC)
finally:
    srv.terminate()
    srv.wait()

if skipped:
    for s in skipped:
        print('SKIP: ' + s)
    sys.exit(SKIP)
print('http2 interop ok')
