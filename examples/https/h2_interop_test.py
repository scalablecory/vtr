#!/usr/bin/env python3
"""HTTP/2 over TLS (RFC 9113 3.2, ALPN "h2") against the https_h2 server: curl with
nghttp2 (--http2: HTTP/2 chosen by ALPN; --http1.1: the same server falls back to
HTTP/1.1) and h2spec 2.6.0 over TLS (-t -k, every test of its suites; through a relay,
since h2spec's TLS stops at 1.2 and the server's starts at 1.3).
Certificates are made fresh by openssl. Without openssl, curl with HTTP2, or the pinned
h2spec (decision 0048): exit 77, a skip, never a pass."""
import asyncio
import hashlib
import os
import queue
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading

SKIP = 77
H2SPEC = os.path.expanduser('~/.local/opt/h2spec-2.6.0/h2spec')
H2SPEC_SHA256 = 'ac679b916bcd46c52314b17c8903d8dffebf0f2357586d272731f6d8bfd5e9f7'
exe = sys.argv[1]
openssl, curl = shutil.which('openssl'), shutil.which('curl')
if not openssl or not curl or 'HTTP2' not in subprocess.run(
        [curl, '-V'], capture_output=True, text=True).stdout:
    print('needs openssl and curl with HTTP2')
    sys.exit(SKIP)
if not os.path.exists(H2SPEC):
    print('needs h2spec 2.6.0 in ' + H2SPEC)
    sys.exit(SKIP)
with open(H2SPEC, 'rb') as f:
    if hashlib.sha256(f.read()).hexdigest() != H2SPEC_SHA256:
        print('h2spec at %s is not the pinned 2.6.0 binary' % H2SPEC)
        sys.exit(1)

work = tempfile.mkdtemp(prefix='vtr-https-h2-')
failures = []


def run(*args):
    return subprocess.run([openssl, *args], cwd=work, capture_output=True, text=True, check=True)


def path(name):
    return os.path.join(work, name)


def check(name, cond, detail=''):
    if cond:
        print('ok   ' + name)
    else:
        print('FAIL ' + name + (': ' + detail if detail else ''))
        failures.append(name)


with open(path('x509.cnf'), 'w') as f:
    f.write('''[req]
distinguished_name = dn
prompt = no
[dn]
CN = vtr https ca
[ca]
basicConstraints = critical,CA:TRUE
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
[leaf]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = serverAuth
subjectAltName = DNS:server.test
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
''')
run('req', '-x509', '-config', 'x509.cnf', '-extensions', 'ca', '-newkey', 'ec', '-pkeyopt',
    'ec_paramgen_curve:P-256', '-nodes', '-keyout', 'ca.key', '-out', 'ca.pem', '-days', '2')
run('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', 'leaf.key')
run('req', '-new', '-config', 'x509.cnf', '-key', 'leaf.key', '-subj', '/CN=server.test',
    '-out', 'leaf.csr')
run('x509', '-req', '-in', 'leaf.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-CAcreateserial',
    '-days', '1', '-extfile', 'x509.cnf', '-extensions', 'leaf', '-out', 'leaf.pem')
run('x509', '-in', 'leaf.pem', '-outform', 'der', '-out', 'leaf.der')
text = run('pkey', '-in', 'leaf.key', '-text', '-noout').stdout
m = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
raw = bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
fd = os.open(path('leaf.raw'), os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
with os.fdopen(fd, 'wb') as f:
    f.write((b'\0' * (32 - len(raw)) + raw)[-32:])

async def pump(reader, writer):
    # What arrives together leaves together: TLS delivers record by record, so the relay
    # gathers for a few milliseconds and writes once, as one TCP write of the peer's would
    # arrive (h2spec's tests of limits send their frames in one write).
    try:
        while True:
            b = await reader.read(65536)
            if not b:
                break
            while len(b) < 16000:
                try:
                    more = await asyncio.wait_for(reader.read(65536), 0.005)
                except asyncio.TimeoutError:
                    break
                if not more:
                    break
                b += more
            writer.write(b)
            await writer.drain()
            if reader.at_eof():
                break
    except (OSError, ssl.SSLError):
        pass
    writer.close()


def start_relay(port):
    down = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    down.load_cert_chain(path('leaf.pem'), path('leaf.key'))
    down.set_alpn_protocols(['h2'])
    up = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    up.load_verify_locations(path('ca.pem'))
    up.minimum_version = ssl.TLSVersion.TLSv1_3
    up.set_alpn_protocols(['h2'])
    ready = queue.Queue()

    async def serve(dr, dw):
        try:
            ur, uw = await asyncio.open_connection('127.0.0.1', port, ssl=up,
                                                   server_hostname='server.test')
        except (OSError, ssl.SSLError):
            dw.close()
            return
        if uw.get_extra_info('ssl_object').selected_alpn_protocol() != 'h2':
            uw.close()
            dw.close()
            return
        await asyncio.gather(pump(dr, uw), pump(ur, dw))

    async def main():
        server = await asyncio.start_server(serve, '127.0.0.1', 0, ssl=down)
        ready.put(server.sockets[0].getsockname()[1])
        await server.serve_forever()

    # One event loop in one thread: an SSL object is never used by two threads at once.
    threading.Thread(target=lambda: asyncio.run(main()), daemon=True).start()
    return ready.get(timeout=30)


srv = subprocess.Popen([exe, 'serve', '--chain', path('leaf.der'), '--key-file', path('leaf.raw'),
                        '--connections', '1000000'], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
try:
    port = int(srv.stdout.readline())
    base = 'https://server.test:%d' % port
    resolve = 'server.test:%d:127.0.0.1' % port

    def get(*args):
        return subprocess.run([curl, '-sS', '--cacert', path('ca.pem'), '--resolve', resolve,
                               '--max-time', '20', *args], capture_output=True, text=True)

    v = get('--http2', '-v', base + '/a', base + '/b', base + '/c')
    check('curl --http2 negotiates h2 by ALPN and sends three requests on one connection',
          v.returncode == 0 and v.stdout.count('hello GET /') == 3 and
          'ALPN: server accepted h2' in v.stderr and '< HTTP/2 200' in v.stderr and
          v.stderr.count('Connected to') == 1, v.stdout + v.stderr[-3000:])
    p = get('--http2', '--data-binary', 'x' * 5000, base + '/up')
    check('curl --http2 POSTs a body', p.stdout == 'hello POST /up 5000', p.stdout + p.stderr)
    h1 = get('--http1.1', '-v', base + '/old')
    check('curl --http1.1 gets HTTP/1.1 from the same server (ALPN http/1.1)',
          h1.returncode == 0 and h1.stdout == 'hello GET /old 0' and
          '< HTTP/1.1 200' in h1.stderr, h1.stdout + h1.stderr[-3000:])
    # h2spec 2.6.0's Go TLS client offers TLS 1.2 at most and the server speaks only TLS
    # 1.3, so h2spec reaches it through a relay: TLS 1.2 with h2spec, TLS 1.3 with ALPN
    # "h2" to the server, the bytes copied unchanged both ways and each side's close
    # passed on. Every frame h2spec sends crosses the server's TLS and HTTP/2 as is.
    relay = start_relay(port)
    r = subprocess.run([H2SPEC, '-t', '-k', '-h', '127.0.0.1', '-p', str(relay), '-o', '5'],
                       capture_output=True, text=True, timeout=500)
    m = re.search(r'(\d+) tests, (\d+) passed, (\d+) skipped, (\d+) failed', r.stdout)
    detail = r.stdout[r.stdout.find('Failures:'):][:4000] if m else r.stdout[-3000:]
    if m:
        total, passed, skipped, failed = map(int, m.groups())
        print('h2spec over TLS: %d tests, %d passed, %d skipped, %d failed' %
              (total, passed, skipped, failed))
    check('h2spec over TLS passes every test',
          m is not None and int(m.group(4)) == 0 and int(m.group(3)) == 0 and
          int(m.group(1)) >= 146 and int(m.group(2)) == int(m.group(1)), detail)
finally:
    srv.terminate()
    out, _ = srv.communicate(timeout=60)
print(out.strip().splitlines()[-1] if out.strip() else '')
shutil.rmtree(work, ignore_errors=True)
if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all https h2 interop checks passed')
