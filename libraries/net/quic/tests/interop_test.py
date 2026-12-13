#!/usr/bin/env python3
"""QUIC interoperability over loopback UDP: aioquic (an independent QUIC and TLS 1.3
implementation) against the quic_hq example's server and client, HTTP/0.9 over QUIC
("hq-interop"). Certificates are made fresh by openssl for each run (valid now).

aioquic's Python: $VTR_AIOQUIC_PYTHON, or ~/.local/opt/aioquic-*/bin/python (a venv made
from checksum-verified wheels). Without it, or without openssl: exit 77, a skip, never a
pass."""
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

SKIP = 77
hq = sys.argv[1:]  # the command: the emulator's words in a cross build, then the binary
peer = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'aioquic_peer.py')
openssl = shutil.which('openssl')
candidates = [os.environ.get('VTR_AIOQUIC_PYTHON', '')] + sorted(
    glob.glob(os.path.expanduser('~/.local/opt/aioquic-*/bin/python')), reverse=True)
python = None
for c in candidates:
    if c and os.path.exists(c) and subprocess.run(
            [c, '-c', 'import aioquic'], capture_output=True).returncode == 0:
        python = c
        break
if not openssl or not python:
    print('needs openssl and aioquic (VTR_AIOQUIC_PYTHON)')
    sys.exit(SKIP)

work = tempfile.mkdtemp(prefix='vtr-quic-interop-')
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


def pattern(n):
    return bytes((i * 7 + 1) & 0xff for i in range(n))


with open(path('x509.cnf'), 'w') as f:
    f.write('''[req]
distinguished_name = dn
prompt = no
[dn]
CN = vtr quic ca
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
run('x509', '-in', 'ca.pem', '-outform', 'der', '-out', 'ca.der')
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


def stop(p):
    try:
        out, _ = p.communicate(timeout=60)
    except subprocess.TimeoutExpired:
        p.kill()
        out, _ = p.communicate()
    return out


# --- aioquic's client against the vtr server -------------------------------------------------

def vtr_server(connections, *extra):
    p = subprocess.Popen([*hq, 'serve', '--chain', path('leaf.der'), '--key-file',
                          path('leaf.raw'), '--connections', str(connections), *extra],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p, p.stdout.readline().strip()


def aioquic_client(port, alpn, *args):
    return subprocess.run([python, peer, 'client', port, path('ca.pem'), alpn, *args],
                          capture_output=True, text=True, timeout=120)


srv, port = vtr_server(5)
got = aioquic_client(port, 'hq-interop', '/hello', '/50000')
hello = b'hello from vtr quic: /hello\n'
want = ['/hello %d %s' % (len(hello), hashlib.sha256(hello).hexdigest()),
        '/50000 50000 %s' % hashlib.sha256(pattern(50000)).hexdigest()]
check('aioquic GETs twice over one QUIC connection from the vtr server',
      all(w in got.stdout for w in want) and 'error' not in got.stdout,
      got.stdout + got.stderr[-2000:])
# ALPN (RFC 9001 8.1): no protocol in common is CRYPTO_ERROR 0x178 from the vtr server.
bad = aioquic_client(port, 'h3', '/hello')
check('the vtr server refuses aioquic offering only h3 with no_application_protocol (0x178)',
      'close 0x178' in bad.stdout, bad.stdout + bad.stderr[-2000:])
# Resumption (review P11T-13): aioquic keeps the vtr server's ticket and resumes with it.
res = aioquic_client(port, 'hq-interop', '--resume', '/hello')
check('aioquic resumes a session with the vtr server\'s ticket',
      res.stdout.count(want[0]) == 2 and 'tls resumed 0' in res.stdout and
      'tls resumed 1' in res.stdout and 'error' not in res.stdout,
      res.stdout + res.stderr[-2000:])
# HelloRetryRequest: aioquic's key shares are for X448 and X25519MLKEM768, which vtr does
# not support; it asks for P-256, which aioquic lists third.
hrr = aioquic_client(port, 'hq-interop', '--groups', 'x448,mlkem,p256', '/hello')
check('the vtr server asks aioquic for another key share (HelloRetryRequest) and completes',
      want[0] in hrr.stdout and 'hello_retry 1' in hrr.stdout and 'error' not in hrr.stdout,
      hrr.stdout + hrr.stderr[-2000:])
out = stop(srv)
check('the vtr server accepted five connections, completed four handshakes (one resumed, one '
      'after a HelloRetryRequest)',
      srv.returncode == 0 and
      'served=4 requests=5 accepted=5 resumed=1 hello_retries=1' in out,
      'exit %s: %s' % (srv.returncode, out))
# Retry (RFC 9000 8.1.2): the vtr server validates aioquic's address first.
srv, port = vtr_server(1, '--retry')
rty = aioquic_client(port, 'hq-interop', '/hello')
check('aioquic completes after the vtr server\'s Retry',
      want[0] in rty.stdout and 'error' not in rty.stdout, rty.stdout + rty.stderr[-2000:])
out = stop(srv)
m = re.search(r'(?<![_\w])retries=(\d+)', out)  # not hello_retries
check('the vtr server sent a Retry and served the connection',
      srv.returncode == 0 and 'served=1 requests=1' in out and m is not None and
      int(m.group(1)) >= 1, 'exit %s: %s' % (srv.returncode, out))

# --- the vtr client against aioquic's server -------------------------------------------------

asrv = subprocess.Popen([python, peer, 'server', path('leaf.pem'), path('leaf.key'), '2'],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
aport = asrv.stdout.readline().strip()
c1 = subprocess.run([*hq, 'get', aport, '--anchor', path('ca.der'), '--path', '/hello'],
                    capture_output=True, timeout=120)
check('the vtr client GETs from the aioquic server',
      c1.returncode == 0 and c1.stdout == b'hello from aioquic: /hello\n',
      repr(c1.stdout[-200:]) + c1.stderr.decode(errors='replace'))
c2 = subprocess.run([*hq, 'get', aport, '--anchor', path('ca.der'), '--path', '/70000'],
                    capture_output=True, timeout=120)
check('the vtr client reads 70000 bytes from the aioquic server',
      c2.returncode == 0 and c2.stdout == pattern(70000),
      'exit %d, %d bytes; ' % (c2.returncode, len(c2.stdout)) +
      c2.stderr.decode(errors='replace'))
out = stop(asrv)
check('the aioquic server answered both', 'answered 2' in out,
      'exit %s: %s' % (asrv.returncode, out[-2000:]))


def aioquic_server(n, *args):
    p = subprocess.Popen([python, peer, 'server', path('leaf.pem'), path('leaf.key'), str(n),
                          *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p, p.stdout.readline().strip()


def vtr_get(port, *args):
    return subprocess.run([*hq, 'get', port, '--anchor', path('ca.der'), '--path', '/hello',
                           *args], capture_output=True, timeout=120)


aio_hello = b'hello from aioquic: /hello\n'
# Resumption with aioquic's tickets (review P11T-13): their size and extensions are
# aioquic's, early_data 0xffffffff included (RFC 9001 4.6.1).
asrv, aport = aioquic_server(2, '--resume')
r = vtr_get(aport, '--resume')
err = r.stderr.decode(errors='replace')
check('the vtr client keeps an aioquic ticket and resumes with it',
      r.returncode == 0 and r.stdout == aio_hello * 2 and 'resumed 0' in err and
      'resumed 1' in err, repr(r.stdout[-200:]) + err)
out = stop(asrv)
check('the aioquic server saw one resumed handshake', 'answered 2 resumed 1' in out, out[-2000:])
# HelloRetryRequest: the vtr client's key share is X25519; this server takes only P-256.
asrv, aport = aioquic_server(1, '--groups', 'p256')
r = vtr_get(aport)
err = r.stderr.decode(errors='replace')
check('the vtr client answers aioquic\'s HelloRetryRequest and completes',
      r.returncode == 0 and r.stdout == aio_hello and 'hello_retried 1' in err,
      repr(r.stdout[-200:]) + err)
out = stop(asrv)
check('the aioquic server sent the HelloRetryRequest', 'hello_retries 1' in out, out[-2000:])
# Retry: aioquic's server validates the vtr client's address first.
asrv, aport = aioquic_server(1, '--retry')
r = vtr_get(aport)
check('the vtr client completes after aioquic\'s Retry',
      r.returncode == 0 and r.stdout == aio_hello,
      repr(r.stdout[-200:]) + r.stderr.decode(errors='replace'))
out = stop(asrv)
check('the aioquic server answered after its Retry', 'answered 1' in out, out[-2000:])

shutil.rmtree(work, ignore_errors=True)
if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all quic interop checks passed')
