#!/usr/bin/env python3
"""HTTP/2 over TLS (RFC 9113 3.2, ALPN "h2") against the https_h2 server: curl with
nghttp2 (--http2: HTTP/2 chosen by ALPN; --http1.1: the same server falls back to
HTTP/1.1) and h2spec 2.6.0 over TLS (-t -k, every test of its suites; through a relay,
since h2spec's TLS stops at 1.2 and the server's starts at 1.3). A client that takes no body
holds the server after one Ctrl-C, and not after a second.
Certificates are made fresh by openssl. Without openssl, curl with HTTP2, or the pinned
h2spec (decision 0048): exit 77, a skip, never a pass."""
import asyncio
import hashlib
import os
import queue
import re
import shutil
import signal
import ssl
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools',
                                'netns'))
import deaf_h2  # noqa: E402
import run_dir  # noqa: E402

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

work = run_dir.make('https-h2')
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

# What the relay saw of the server's side (review P11T-9): connections whose TLS handshake
# with the server failed, whose ALPN was not "h2", and TLS errors on the server's side
# after the handshake (an alert from the server, a record it got wrong). h2spec counts a
# closed connection as the outcome of every "connection error" test, so a TLS failure
# underneath would pass there; these counters, and the server's own, say there was none.
#
# OpenSSL (3.x) fails a read with APPLICATION_DATA_AFTER_CLOSE_NOTIFY when the peer's data
# arrives after its own side sent close_notify, though RFC 8446 6.1 lets the peer keep
# sending until its close_notify. When h2spec's side ends first the relay closes its
# side to the server (close_notify) while the server may still be writing its GOAWAY:
# such an error is the relay's half-close, not the server's, and is counted apart.
relay_stats = {'h2': 0, 'not_h2': 0, 'connect_failed': 0, 'server_tls_errors': [],
               'after_relay_close': 0}


async def pump(reader, writer, server_reads, closed):
    # What arrives together leaves together: TLS delivers record by record, so the relay
    # gathers for a few milliseconds and writes once, as one TCP write of the peer's would
    # arrive (h2spec's tests of limits send their frames in one write). This re-chunks
    # h2spec's bytes: the server's records do not follow h2spec's writes.
    on_server = server_reads  # whether the operation in progress is on the server's side
    try:
        while True:
            on_server = server_reads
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
            on_server = not server_reads
            writer.write(b)
            await writer.drain()
            if reader.at_eof():
                break
    except ssl.SSLError as e:
        if on_server and closed['up'] and 'APPLICATION_DATA_AFTER_CLOSE_NOTIFY' in str(e):
            relay_stats['after_relay_close'] += 1
        elif on_server:
            relay_stats['server_tls_errors'].append(str(e))
    except OSError:
        pass  # h2spec's side ended abruptly, or the server closed after its GOAWAY
    if not server_reads:
        closed['up'] = True  # the relay's close_notify to the server follows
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
            relay_stats['connect_failed'] += 1
            dw.close()
            return
        if uw.get_extra_info('ssl_object').selected_alpn_protocol() != 'h2':
            relay_stats['not_h2'] += 1
            uw.close()
            dw.close()
            return
        relay_stats['h2'] += 1
        closed = {'up': False}
        await asyncio.gather(pump(dr, uw, False, closed), pump(ur, dw, True, closed))

    async def main():
        server = await asyncio.start_server(serve, '127.0.0.1', 0, ssl=down)
        ready.put(server.sockets[0].getsockname()[1])
        await server.serve_forever()

    # One event loop in one thread: an SSL object is never used by two threads at once.
    threading.Thread(target=lambda: asyncio.run(main()), daemon=True).start()
    return ready.get(timeout=30)


# With a number of streams: h2spec skips its case of one too many where none is announced.
srv = subprocess.Popen([exe, 'serve', '--chain', path('leaf.der'), '--key-file', path('leaf.raw'),
                        '--connections', '1000000', '--streams', '100'], stdout=subprocess.PIPE,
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
    # "h2" to the server, the bytes copied both ways (re-chunked: see pump) and each
    # side's close passed on. What this proves: h2spec's frames reach the server's HTTP/2
    # through its TLS 1.3 stream, every connection negotiated "h2" by ALPN at the server,
    # and no TLS failure happened underneath (the relay's and the server's counters, the
    # server's exit status). It is not evidence of TLS conformance (the relay's own TLS
    # client talks to the server) nor of record boundaries h2spec chose.
    relay = start_relay(port)
    r = subprocess.run([H2SPEC, '-t', '-k', '-h', '127.0.0.1', '-p', str(relay), '-o', '5'],
                       capture_output=True, text=True, timeout=500)
    m = re.search(r'(\d+) tests, (\d+) passed, (\d+) skipped, (\d+) failed', r.stdout)
    detail = r.stdout[r.stdout.find('Failures:'):][:4000] if m else r.stdout[-3000:]
    total = 0
    if m:
        total, passed, skipped, failed = map(int, m.groups())
        print('h2spec over TLS: %d tests, %d passed, %d skipped, %d failed' %
              (total, passed, skipped, failed))
    check('h2spec over TLS passes every test',
          m is not None and int(m.group(4)) == 0 and int(m.group(3)) == 0 and
          int(m.group(1)) >= 146 and int(m.group(2)) == int(m.group(1)), detail)
    print('relay: %d connections with h2, %d without, %d handshakes failed, %d server TLS '
          'errors (%d data after the relay\'s own close_notify)' %
          (relay_stats['h2'], relay_stats['not_h2'], relay_stats['connect_failed'],
           len(relay_stats['server_tls_errors']), relay_stats['after_relay_close']))
    check('every relayed connection negotiated h2 with the server, with no TLS error on '
          'the server\'s side',
          relay_stats['h2'] >= total > 0 and relay_stats['not_h2'] == 0 and
          relay_stats['connect_failed'] == 0 and not relay_stats['server_tls_errors'],
          '; '.join(relay_stats['server_tls_errors'][:5]))
finally:
    # SIGTERM: the server ends its connections and reports its counters (run_serve).
    srv.terminate()
    out, _ = srv.communicate(timeout=60)
last = out.strip().splitlines()[-1] if out.strip() else ''
print(last)
counts = dict(kv.split('=') for kv in last.split() if '=' in kv)
check('the server exits 0 after SIGTERM: no failed handshake, no TLS alert sent or received',
      srv.returncode == 0 and counts.get('failures') == '0' and
      counts.get('alerts_sent') == '0' and counts.get('alerts_received') == '0', last)
check('the server served every relayed connection over HTTP/2 (ALPN h2)',
      int(counts.get('h2', '0')) >= relay_stats['h2'] + 2, last)

# --- Ctrl-C while a client takes no body ----------------------------------------------------

srv = subprocess.Popen([exe, 'serve', '--chain', path('leaf.der'), '--key-file', path('leaf.raw'),
                        '--connections', '2'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True)
try:
    with deaf_h2.connect('127.0.0.1', int(srv.stdout.readline())):
        srv.send_signal(signal.SIGINT)
        time.sleep(1)
        check('after one Ctrl-C the server waits for a client of HTTP/2 that takes no body',
              srv.poll() is None)
        srv.send_signal(signal.SIGINT)
        try:
            srv.wait(timeout=10)  # the answer alone would have 30 s
        except subprocess.TimeoutExpired:
            pass
        check('a second Ctrl-C ends the server at once, over HTTP/2 too', srv.poll() is not None)
finally:
    srv.kill()
    srv.communicate()
if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all https h2 interop checks passed')
