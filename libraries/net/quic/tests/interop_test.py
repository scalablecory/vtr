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
hq = sys.argv[1]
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

srv = subprocess.Popen([hq, 'serve', '--chain', path('leaf.der'), '--key-file', path('leaf.raw'),
                        '--connections', '2'], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
port = srv.stdout.readline().strip()
got = subprocess.run([python, peer, 'client', port, path('ca.pem'), 'hq-interop', '/hello',
                      '/50000'], capture_output=True, text=True, timeout=120)
hello = b'hello from vtr quic: /hello\n'
want = ['/hello %d %s' % (len(hello), hashlib.sha256(hello).hexdigest()),
        '/50000 50000 %s' % hashlib.sha256(pattern(50000)).hexdigest()]
check('aioquic GETs twice over one QUIC connection from the vtr server',
      all(w in got.stdout for w in want) and 'error' not in got.stdout,
      got.stdout + got.stderr[-2000:])
# ALPN (RFC 9001 8.1): no protocol in common is CRYPTO_ERROR 0x178 from the vtr server.
bad = subprocess.run([python, peer, 'client', port, path('ca.pem'), 'h3', '/hello'],
                     capture_output=True, text=True, timeout=120)
check('the vtr server refuses aioquic offering only h3 with no_application_protocol (0x178)',
      'close 0x178' in bad.stdout, bad.stdout + bad.stderr[-2000:])
out = stop(srv)
check('the vtr server accepted two connections and completed one handshake',
      srv.returncode == 0 and 'served=1 requests=2 accepted=2' in out, out)

# --- the vtr client against aioquic's server -------------------------------------------------

asrv = subprocess.Popen([python, peer, 'server', path('leaf.pem'), path('leaf.key'), '2'],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
aport = asrv.stdout.readline().strip()
c1 = subprocess.run([hq, 'get', aport, '--anchor', path('ca.der'), '--path', '/hello'],
                    capture_output=True, timeout=120)
check('the vtr client GETs from the aioquic server',
      c1.returncode == 0 and c1.stdout == b'hello from aioquic: /hello\n',
      repr(c1.stdout[-200:]) + c1.stderr.decode(errors='replace'))
c2 = subprocess.run([hq, 'get', aport, '--anchor', path('ca.der'), '--path', '/70000'],
                    capture_output=True, timeout=120)
check('the vtr client reads 70000 bytes from the aioquic server',
      c2.returncode == 0 and c2.stdout == pattern(70000),
      '%d bytes; ' % len(c2.stdout) + c2.stderr.decode(errors='replace'))
out = stop(asrv)
check('the aioquic server answered both', 'answered 2' in out, out[-2000:])

shutil.rmtree(work, ignore_errors=True)
if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all quic interop checks passed')
