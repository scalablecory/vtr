#!/usr/bin/env python3
"""HTTPS interoperability over loopback: curl (an independent HTTP and TLS client) against
the example's HTTPS server, and the example's HTTPS client against `openssl s_server -www`
(an independent TLS server that answers HTTP GET). Certificates are made fresh by openssl
for each run (valid now). Without curl or openssl: exit 77, a skip, never a pass."""
import os
import re
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools',
                                'netns'))
import run_dir  # noqa: E402

SKIP = 77
https = sys.argv[1]
openssl, curl = shutil.which('openssl'), shutil.which('curl')
if not openssl or not curl:
    print('needs openssl and curl')
    sys.exit(SKIP)
version = subprocess.run([openssl, 'version'], capture_output=True, text=True).stdout
if not version.startswith('OpenSSL 3'):
    print('needs OpenSSL 3, found: ' + version)
    sys.exit(SKIP)
curl_version = subprocess.run([curl, '--version'], capture_output=True, text=True).stdout
if 'TLS' not in curl_version and 'SSL' not in curl_version:
    print('curl has no TLS')
    sys.exit(SKIP)

work = run_dir.make('https-interop')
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
# The server reads its key from a file (never the command line, which every local user
# can read in /proc), readable by this user only.
fd = os.open(path('leaf.raw'), os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
with os.fdopen(fd, 'wb') as f:
    f.write((b'\0' * (32 - len(raw)) + raw)[-32:])

# --- curl against the HTTPS server ----------------------------------------------------------

srv = subprocess.Popen([https, 'serve', '--chain', path('leaf.der'), '--key-file',
                        path('leaf.raw'), '--connections', '2'], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
port = int(srv.stdout.readline())
base = 'https://server.test:%d' % port
resolve = 'server.test:%d:127.0.0.1' % port
got = subprocess.run([curl, '-sS', '--tlsv1.3', '--cacert', path('ca.pem'), '--resolve', resolve,
                      '-o', '-', '-w', '\\n%{http_code} %{http_version}', base + '/first',
                      base + '/again'], capture_output=True, text=True, timeout=60)
check('curl GETs twice over one TLS 1.3 connection to the HTTPS server',
      got.returncode == 0 and 'hello GET /first 0' in got.stdout and
      'hello GET /again 0' in got.stdout and got.stdout.count('200 1.1') == 2,
      got.stdout + got.stderr)
post = subprocess.run([curl, '-sS', '--tlsv1.3', '--cacert', path('ca.pem'), '--resolve', resolve,
                       '--data-binary', 'x' * 30000, base + '/post'], capture_output=True,
                      text=True, timeout=60)
check('curl POSTs a body of several records to the HTTPS server',
      post.returncode == 0 and post.stdout == 'hello POST /post 30000', post.stdout + post.stderr)
try:
    out, _ = srv.communicate(timeout=60)
except subprocess.TimeoutExpired:
    srv.kill()
    out, _ = srv.communicate()
check('the HTTPS server saw two handshakes and three requests, no failure',
      srv.returncode == 0 and 'handshakes=2 failures=0 requests=3' in out, out)

# --- Ctrl-C while a client reads nothing ----------------------------------------------------

srv = subprocess.Popen([https, 'serve', '--chain', path('leaf.der'), '--key-file',
                        path('leaf.raw'), '--connections', '2'], stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True)
try:
    port = int(srv.stdout.readline())
    trust = ssl.create_default_context(cafile=path('ca.pem'))
    with socket.create_connection(('127.0.0.1', port), timeout=10) as tcp:
        with trust.wrap_socket(tcp, server_hostname='server.test') as deaf:
            deaf.settimeout(2)
            stuck = False
            try:
                for _ in range(20000):  # 40 MB at most
                    deaf.sendall(b'GET /deaf HTTP/1.1\r\nHost: server.test\r\n\r\n' * 50)
            except TimeoutError:
                stuck = True  # the server waits for room for its answers
            check('a client that reads nothing stops the HTTPS server in a send', stuck)
            srv.send_signal(signal.SIGINT)
            time.sleep(1)
            check('after one Ctrl-C the HTTPS server waits for that client', srv.poll() is None)
            srv.send_signal(signal.SIGINT)
            try:
                srv.wait(timeout=10)  # the send alone would have 30 s
            except subprocess.TimeoutExpired:
                pass
            check('a second Ctrl-C ends the HTTPS server at once', srv.poll() is not None)
finally:
    srv.kill()
    srv.communicate()

# --- The HTTPS client against openssl s_server -www -----------------------------------------


def free_port():
    with socket.socket() as so:
        so.bind(('127.0.0.1', 0))
        return so.getsockname()[1]


port = free_port()
s_server = subprocess.Popen([openssl, 's_server', '-accept', str(port), '-tls1_3', '-www',
                             '-naccept', '1', '-cert', path('leaf.pem'), '-key', path('leaf.key')],
                            cwd=work, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
end = time.time() + 15
while time.time() < end:  # s_server prints ACCEPT once it listens
    line = s_server.stdout.readline()
    if not line or 'ACCEPT' in line:
        break
c = subprocess.run([https, 'get', str(port), '--anchor', path('ca.der')], capture_output=True,
                   text=True, timeout=60)
try:
    s_server.wait(timeout=30)
except subprocess.TimeoutExpired:
    s_server.kill()
check('the HTTPS client GETs from openssl s_server -www',
      c.returncode == 0 and 'status 200' in c.stderr and 'TLSv1.3' in c.stdout and
      'Ciphers supported' in c.stdout, c.stdout[-800:] + c.stderr)

if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all https interop checks passed')
