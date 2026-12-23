#!/usr/bin/env python3
"""hello_web_qns (qns/qns.cpp) against curl over HTTP/3 (decision 0222), on loopback: a
directory's files served whole with their Content-Length, HEAD answered with the head
alone, and 404 for what is not a regular file directly in the directory (a subdirectory, a
symbolic link out of it, a missing name, a parent's path, an escape). Exit 77 (a skip)
without curl's HTTP/3 build (tools/interop/fetch-curl-h3.sh) or openssl.

usage: qns_test.py HELLO_WEB_QNS"""
import os
import shutil
import socket
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import h3_fetch  # noqa: E402

SKIP = 77
BIG = 1_000_003  # several QUIC flow-control windows, and not a multiple of the read chunk


def free_udp_port():
    """A UDP port free on loopback now."""
    with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as s:
        s.bind(('::', 0))
        return s.getsockname()[1]


def credentials(work):
    """A P-256 self-signed certificate for localhost in `work`: (chain.der, key.hex)."""
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt',
                    'ec_paramgen_curve:P-256', '-nodes', '-keyout', 'key.pem', '-out',
                    'cert.pem', '-days', '2', '-subj', '/CN=localhost', '-addext',
                    'subjectAltName=DNS:localhost'], cwd=work, check=True, capture_output=True)
    subprocess.run(['openssl', 'x509', '-in', 'cert.pem', '-outform', 'der', '-out',
                    'chain.der'], cwd=work, check=True, capture_output=True)
    text = subprocess.run(['openssl', 'pkey', '-in', 'key.pem', '-text', '-noout'], cwd=work,
                          check=True, capture_output=True, text=True).stdout
    lines = text.split('priv:', 1)[1].split('pub:', 1)[0]
    digits = ''.join(c for c in lines if c in '0123456789abcdef')[-64:].rjust(64, '0')
    with open(os.path.join(work, 'key.hex'), 'w') as f:
        f.write(digits + '\n')
    return os.path.join(work, 'chain.der'), os.path.join(work, 'key.hex')


def curl(path_url, *extra):
    """curl --http3-only on one URL: (exit code, headers, body bytes). With -I among `extra`
    curl writes the head itself (-D would write it twice)."""
    dump = [] if '-I' in extra else ['-D', '-']
    run = subprocess.run([CURL, '-sS', '-k', '--http3-only', '--path-as-is', '--max-time', '20',
                          *dump, *extra, path_url], capture_output=True, timeout=60,
                         check=False)
    head, _, body = run.stdout.partition(b'\r\n\r\n')
    return run.returncode, head.decode('latin-1'), body


def status_of(head):
    """The status of a response head ("HTTP/3 200"), or 0."""
    words = head.split('\r\n', 1)[0].split()
    return int(words[1]) if len(words) > 1 and words[1].isdigit() else 0


def length_of(head):
    """The content-length field's value, or None."""
    for line in head.split('\r\n')[1:]:
        name, _, value = line.partition(':')
        if name.strip().lower() == 'content-length':
            return int(value.strip())
    return None


def main(argv):
    global CURL
    if len(argv) != 2:
        print(__doc__.rsplit('\n', 1)[-1], file=sys.stderr)
        return 2
    CURL = h3_fetch.curl_h3()
    if CURL is None or shutil.which('openssl') is None:
        print('SKIP: no curl with HTTP/3 (tools/interop/fetch-curl-h3.sh) or no openssl')
        return SKIP
    failures = []
    with tempfile.TemporaryDirectory() as work:
        chain, key = credentials(work)
        www = os.path.join(work, 'www')
        os.mkdir(www)
        os.mkdir(os.path.join(www, 'sub'))
        with open(os.path.join(www, 'small'), 'wb') as f:
            f.write(b'hello\n')
        big = os.urandom(BIG)
        with open(os.path.join(www, 'big'), 'wb') as f:
            f.write(big)
        with open(os.path.join(work, 'outside'), 'wb') as f:
            f.write(b'not served\n')
        os.symlink(os.path.join(work, 'outside'), os.path.join(www, 'link'))
        port = free_udp_port()
        server = subprocess.Popen([argv[1], '--tls-chain', chain, '--tls-key', key, '--www', www,
                                   '--https-port', str(port)], stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True)
        try:
            ready = server.stdout.readline()
            if 'h3 on UDP port %d' % port not in ready:
                print('FAIL the server did not start: %r' % ready)
                return 1
            base = 'https://localhost:%d' % port
            for name, want in (('small', b'hello\n'), ('big', big)):
                code, head, body = curl(base + '/' + name)
                if code != 0 or status_of(head) != 200 or body != want or \
                        length_of(head) != len(want):
                    failures.append('GET /%s: exit %d, %r, %d bytes' % (name, code,
                                                                       head[:200], len(body)))
            code, head, body = curl(base + '/big', '-I')
            if code != 0 or status_of(head) != 200 or length_of(head) != BIG or body:
                failures.append('HEAD /big: exit %d, %r, %d bytes' % (code, head[:200],
                                                                      len(body)))
            for path in ('/sub', '/link', '/nothere', '/../outside', '/%2e%2e/outside',
                         '/sub/', '/small?x', '/'):
                code, head, body = curl(base + path)
                if code != 0 or status_of(head) != 404 or b'not served' in body:
                    failures.append('GET %s: exit %d, %r, not a 404' % (path, code, head[:200]))
            if server.poll() is not None:
                failures.append('the server exited (%d)' % server.returncode)
        finally:
            server.terminate()
            try:
                server.wait(timeout=10)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
    for f in failures:
        print('FAIL ' + f)
    if not failures:
        print('hello_web_qns: 2 files, HEAD and 8 refusals over HTTP/3')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
