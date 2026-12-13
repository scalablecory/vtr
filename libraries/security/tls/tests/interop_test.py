#!/usr/bin/env python3
"""Interoperability of the TLS 1.3 client and server state machines with OpenSSL (an
independent implementation), over loopback TCP: the vtr server (tests/interop_peer.cpp)
against `openssl s_client`, and the vtr client against `openssl s_server -rev`, across
every cipher suite and group, a HelloRetryRequest each way (also within a resumption),
each certificate type and signature scheme (ECDSA P-256 and P-384, Ed25519, and RSA-PSS
with SHA-256, 384 and 512 for the client's verification), the server's refusal of
RSA-only signature_algorithms, ALPN, SNI, ticket resumption, KeyUpdate both ways
(requested by either side), padded records and records cut to 512 bytes each way,
close_notify from either side first, and the exporter. Certificates are made fresh by
openssl for each run (valid now). Without openssl: exit 77, a skip, never a pass.

Usage: interop_test.py [EMULATOR...] PEER. A cross build passes its emulator's command
(CMAKE_CROSSCOMPILING_EMULATOR) before the peer, which then runs through it."""
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

SKIP = 77
peer = sys.argv[1:]  # the peer's command: the emulator's words, if any, then the binary
openssl = shutil.which('openssl')
if not openssl:
    print('openssl is not installed')
    sys.exit(SKIP)
version = subprocess.run([openssl, 'version'], capture_output=True, text=True).stdout
if not version.startswith('OpenSSL 3'):
    print('needs OpenSSL 3 for TLS 1.3 and its s_client commands, found: ' + version)
    sys.exit(SKIP)
print(version.strip())

work = tempfile.mkdtemp(prefix='vtr-tls-interop-')
failures = []


def run(*args, **kw):
    return subprocess.run([openssl, *args], cwd=work, capture_output=True, text=True,
                          check=True, **kw)


def path(name):
    return os.path.join(work, name)


# --- Credentials --------------------------------------------------------------------------

with open(path('x509.cnf'), 'w') as f:
    f.write('''[req]
distinguished_name = dn
prompt = no
[dn]
CN = vtr interop ca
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

KEYS = {
    'p256': ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256'],
    'p384': ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-384'],
    'ed25519': ['-algorithm', 'ED25519'],
    'rsa': ['-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048'],
}
SCALAR = {'p256': 32, 'p384': 48, 'ed25519': 32}
for name, gen in KEYS.items():
    run('genpkey', *gen, '-out', name + '.key')
    run('req', '-new', '-config', 'x509.cnf', '-key', name + '.key', '-subj', '/CN=server.test',
        '-out', name + '.csr')
    run('x509', '-req', '-in', name + '.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key',
        '-CAcreateserial', '-days', '1', '-extfile', 'x509.cnf', '-extensions', 'leaf', '-out',
        name + '.pem')
    run('x509', '-in', name + '.pem', '-outform', 'der', '-out', name + '.der')


def private_hex(name):
    """The private scalar or seed, from `openssl pkey -text`, at its fixed size."""
    text = run('pkey', '-in', name + '.key', '-text', '-noout').stdout
    m = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
    raw = bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
    size = SCALAR[name]
    raw = raw[-size:] if len(raw) >= size else b'\0' * (size - len(raw)) + raw
    return raw.hex()


def summaries(text, who):
    out = []
    for line in text.splitlines():
        if line.startswith(who + ' '):
            out.append(dict(kv.split('=', 1) for kv in line.split()[1:]))
    return out


def check(name, cond, detail=''):
    if cond:
        print('ok   ' + name)
    else:
        print('FAIL ' + name + (': ' + detail if detail else ''))
        failures.append(name)


# --- The vtr server against s_client -------------------------------------------------------

class reader(threading.Thread):
    def __init__(self, stream):
        super().__init__(daemon=True)
        self.stream, self.text, self.lock = stream, '', threading.Lock()
        self.start()

    def run(self):
        for line in self.stream:
            with self.lock:
                self.text += line

    def wait_for(self, needle, timeout=15):
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                if needle in self.text:
                    return True
            time.sleep(0.02)
        return False


def s_client(port, *opts, lines=('hello',), commands=(), expect_fail=False):
    """Runs s_client against the vtr server: each line is sent and its echo awaited; each
    command (K: KeyUpdate asking for the peer's) is sent after the first line."""
    p = subprocess.Popen([openssl, 's_client', '-connect', '127.0.0.1:%d' % port, '-tls1_3',
                          '-CAfile', path('ca.pem'), '-verify_return_error', '-verify_hostname',
                          'server.test', '-no_ign_eof', *opts],
                         cwd=work, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    r = reader(p.stdout)
    ok = True
    if not expect_fail:
        for i, line in enumerate(lines):
            p.stdin.write(line + '\n')
            p.stdin.flush()
            ok = ok and r.wait_for('vtr:' + line)
            if i == 0:
                for c in commands:
                    p.stdin.write(c + '\n')
                    p.stdin.flush()
                    time.sleep(0.2)
        r.wait_for('NewSessionTicket', timeout=1)  # -sess_out needs the ticket read
        time.sleep(0.2)
    try:
        p.stdin.close()
    except BrokenPipeError:
        pass
    p.wait(timeout=30)
    r.join(timeout=5)
    return ok, r.text


def vtr_server(key, *opts, connections=1):
    p = subprocess.Popen([*peer, 'server', '--chain', path(key + '.der'), '--key-type', key,
                          '--key', private_hex(key), '--connections', str(connections), *opts],
                         stdout=subprocess.PIPE, text=True)
    port = int(p.stdout.readline())
    return p, port


def finish(p):
    out, _ = p.communicate(timeout=60)
    return summaries(out, 'server')


GROUPS = {'x25519': '001d', 'P-256': '0017', 'P-384': '0018'}
SUITES = {'TLS_AES_128_GCM_SHA256': '1301', 'TLS_AES_256_GCM_SHA384': '1302',
          'TLS_CHACHA20_POLY1305_SHA256': '1303'}

# Every suite with every group (s_client shares the one group it is given: no retry).
combos = [(s, g) for s in SUITES for g in GROUPS]
srv, port = vtr_server('p256', connections=len(combos))
texts = []
for suite, group in combos:
    ok, text = s_client(port, '-ciphersuites', suite, '-groups', group)
    texts.append((suite, group, ok, text))
results = finish(srv)
for (suite, group, ok, text), s in zip(texts, results):
    name = 'vtr server, s_client %s %s' % (suite, group)
    check(name, ok and 'Verification: OK' in text and ('Cipher is ' + suite) in text and
          s['suite'] == SUITES[suite] and s['group'] == GROUPS[group] and s['retry'] == '0' and
          s['failed'] == '0' and s['peer_closed'] == '1', str(s) + text[-600:])

# A HelloRetryRequest: s_client's first group is one vtr does not implement.
srv, port = vtr_server('p256')
ok, text = s_client(port, '-groups', 'ffdhe2048:P-256')
s = finish(srv)[0]
check('vtr server sends a HelloRetryRequest (s_client shares ffdhe2048)',
      ok and s['retry'] == '1' and s['group'] == '0017', str(s) + text[-600:])

# A HelloRetryRequest in a resumption: the binders are recomputed over the retry's
# transcript (RFC 8446 4.2.11.2) and the server checks them.
srv, port = vtr_server('p256', connections=2)
ok1, t1 = s_client(port, '-groups', 'ffdhe2048:P-256', '-sess_out', path('hrr-session.pem'))
ok2, t2 = s_client(port, '-groups', 'ffdhe2048:P-256', '-sess_in', path('hrr-session.pem'))
s = finish(srv)
check('vtr server resumes s_client\'s session after a HelloRetryRequest',
      ok1 and ok2 and 'Reused, TLSv1.3' in t2 and s[1]['resumed'] == '1' and
      s[1]['retry'] == '1' and s[1]['failed'] == '0', str(s) + t2[-600:])

# Each certificate type the server signs with, offered as s_client's only scheme
# (signature_algorithms, RFC 8446 4.2.3), and its refusal when s_client offers only schemes
# the key cannot make: handshake_failure (4.1.1; RSA signing is outside decision 0045).
for key, scheme in (('p256', 'ecdsa_secp256r1_sha256'), ('p384', 'ecdsa_secp384r1_sha384'),
                    ('ed25519', 'ed25519')):
    srv, port = vtr_server(key, connections=2)
    ok, text = s_client(port, '-sigalgs', scheme)
    ok2, text2 = s_client(port, '-sigalgs', 'rsa_pss_rsae_sha256:rsa_pss_rsae_sha384',
                          expect_fail=True)
    s = finish(srv)
    check('vtr server signs with %s (%s)' % (key, scheme),
          ok and 'Verification: OK' in text and ('Peer signature type: ' in text) and
          s[0]['failed'] == '0', str(s[0]) + text[-600:])
    check('vtr server with a %s key refuses RSA-only signature_algorithms' % key,
          s[1]['failed'] == '1' and s[1]['alert'] == '40' and
          re.search(r'alert (number 40|handshake failure)', text2, re.I) is not None,
          str(s[1]) + text2[-600:])

# Records padded by s_client (RFC 8446 5.4) and application data split into small records.
srv, port = vtr_server('p256', connections=2)
ok, text = s_client(port, '-record_padding', '512')
ok2, text2 = s_client(port, '-max_send_frag', '512', lines=('x' * 3000,))
s = finish(srv)
check('vtr server reads s_client\'s padded records', ok and s[0]['failed'] == '0',
      str(s[0]) + text[-600:])
check('vtr server reassembles a line over 512-byte records', ok2 and s[1]['failed'] == '0',
      str(s[1]) + text2[-600:])

# close_notify from the server first (RFC 8446 6.1): s_client reads it, answers with its own.
srv, port = vtr_server('p256')
ok, text = s_client(port, '-msg', lines=('hello', 'close'))
s = finish(srv)[0]
check('vtr server closes first; s_client reads its close_notify and answers',
      ok and '<<< TLS 1.3, Alert [length 0002], warning close_notify' in text and
      s['peer_closed'] == '1' and s['failed'] == '0', str(s) + text[-800:])

# ALPN (the server's preference wins) and SNI (a name it does not serve: unrecognized_name).
srv, port = vtr_server('p256', '--alpn', 'http/1.1,h2', '--names', 'server.test', connections=2)
ok, text = s_client(port, '-alpn', 'h2,http/1.1', '-servername', 'server.test')
check('vtr server ALPN and SNI', ok and 'ALPN protocol: http/1.1' in text, text[-600:])
ok, text = s_client(port, '-servername', 'other.test', expect_fail=True)
s = finish(srv)
check('vtr server refuses an unknown name with unrecognized_name',
      s[1]['failed'] == '1' and s[1]['alert'] == '112' and
      re.search(r'alert (number 112|unrecognized name)', text, re.I) is not None,
      str(s[1]) + text[-600:])

# Resumption: s_client saves the ticket, then offers it.
srv, port = vtr_server('p256', '--tickets', '2', connections=2)
ok1, t1 = s_client(port, '-sess_out', path('session.pem'))
ok2, t2 = s_client(port, '-sess_in', path('session.pem'))
s = finish(srv)
check('vtr server resumes s_client\'s session', ok1 and ok2 and 'Reused, TLSv1.3' in t2 and
      s[1]['resumed'] == '1' and s[0]['resumed'] == '0', str(s) + t2[-600:])

# KeyUpdate both ways: s_client asks (K), and the server asks (an update-keys line; a
# line that starts with K, Q, R or B is an s_client command and is not sent).
srv, port = vtr_server('p256')
ok, text = s_client(port, lines=('hello', 'update-keys', 'after'), commands=('K',))
s = finish(srv)[0]
check('KeyUpdate both ways with s_client', ok and int(s['key_updates_received']) >= 2 and
      int(s['key_updates_sent']) >= 2 and s['failed'] == '0', str(s) + text[-600:])

# The exporter (RFC 8446 7.5): s_client's keying material for the same label, no context.
srv, port = vtr_server('p256')
ok, text = s_client(port, '-keymatexport', 'EXPORTER-vtr-interop', '-keymatexportlen', '32')
s = finish(srv)[0]
m = re.search(r'Keying material: ([0-9A-F]+)', text)
check('vtr server exporter (RFC 8446 7.5) equals s_client\'s',
      ok and m is not None and s['exporter'] == m.group(1), str(s) + text[-600:])

# --- The vtr client against s_server -------------------------------------------------------


def free_port():
    with socket.socket() as so:
        so.bind(('127.0.0.1', 0))
        return so.getsockname()[1]


def against_s_server(key, *opts, client_opts=(), naccept=1, full=False, rev=True):
    # Without -rev, s_server echoes its stdin to the client: a pipe left open sends nothing
    # (EOF on stdin would end the connection).
    port = free_port()
    srv = subprocess.Popen([openssl, 's_server', '-accept', str(port), '-tls1_3',
                            *(['-rev'] if rev else []),
                            '-naccept', str(naccept), '-cert', path(key + '.pem'), '-key',
                            path(key + '.key'), *opts], cwd=work,
                           stdin=subprocess.DEVNULL if rev else subprocess.PIPE,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    r = reader(srv.stdout)
    if not r.wait_for('ACCEPT'):
        srv.kill()
        return None, r.text
    c = subprocess.run([*peer, 'client', '--port', str(port), '--anchor', path('ca.der'),
                        *client_opts], capture_output=True, text=True, timeout=60)
    try:
        srv.wait(timeout=30)
    except subprocess.TimeoutExpired:
        srv.kill()
    return (c.returncode, summaries(c.stdout, 'client')), \
        c.stdout + c.stderr + (r.text if full else r.text[-600:])


for suite, group in combos:
    res, text = against_s_server('p256', '-ciphersuites', suite, '-groups', group)
    ok = res and res[0] == 0 and res[1]
    s = res[1][0] if ok else {}
    check('vtr client, s_server %s %s' % (suite, group),
          ok and s['suite'] == SUITES[suite] and s['group'] == GROUPS[group] and
          s['retry'] == ('0' if group == 'x25519' else '1') and s['peer_closed'] == '1', text)

for key, scheme in (('p256', '0403'), ('p384', '0503'), ('ed25519', '0807'), ('rsa', '0804')):
    res, text = against_s_server(key)
    ok = res and res[0] == 0 and res[1]
    check('vtr client verifies s_server\'s %s certificate (scheme %s)' % (key, scheme),
          ok and res[1][0]['scheme'] == scheme, text)

res, text = against_s_server('p256', '-alpn', 'http/1.1', client_opts=('--alpn', 'h2,http/1.1'))
check('vtr client ALPN', res and res[0] == 0 and res[1][0]['alpn'] == 'http/1.1', text)

res, text = against_s_server('p256', naccept=2, client_opts=('--resume',))
check('vtr client resumes with s_server\'s ticket',
      res and res[0] == 0 and len(res[1]) == 2 and res[1][0]['resumed'] == '0' and
      res[1][1]['resumed'] == '1', text)

# A HelloRetryRequest in the resumption too (s_server wants P-256, the client shares x25519):
# the client recomputes its binders over the retry's transcript (RFC 8446 4.2.11.2).
res, text = against_s_server('p256', '-groups', 'P-256', naccept=2, client_opts=('--resume',))
check('vtr client resumes with s_server\'s ticket after a HelloRetryRequest',
      res and res[0] == 0 and len(res[1]) == 2 and res[1][1]['resumed'] == '1' and
      res[1][1]['retry'] == '1', text)

# s_server restricted to one signature scheme for its RSA key (RSA-PSS, RFC 8446 4.2.3).
for scheme, code in (('rsa_pss_rsae_sha384', '0805'), ('rsa_pss_rsae_sha512', '0806')):
    res, text = against_s_server('rsa', '-sigalgs', scheme)
    check('vtr client verifies s_server\'s %s' % scheme,
          res and res[0] == 0 and res[1][0]['scheme'] == code, text)

# s_server's padded records (5.4), and its records cut to 512 bytes: the Certificate and
# the rest of its flight reassembled across records (5.1).
res, text = against_s_server('rsa', '-record_padding', '512')
check('vtr client reads s_server\'s padded records', res and res[0] == 0, text)
res, text = against_s_server('rsa', '-max_send_frag', '512')
check('vtr client reassembles s_server\'s flight from 512-byte records', res and res[0] == 0,
      text)

res, text = against_s_server('p256', client_opts=('--key-update',))
check('vtr client KeyUpdate, s_server answers',
      res and res[0] == 0 and int(res[1][0]['key_updates_received']) >= 1, text)


def s_server_commands(commands, wait_for):
    """s_server without -rev: once the handshake is done, its stdin lines go to the vtr
    client (K: a KeyUpdate asking for the client's)."""
    port = free_port()
    srv = subprocess.Popen([openssl, 's_server', '-accept', str(port), '-tls1_3', '-naccept',
                            '1', '-cert', path('p256.pem'), '-key', path('p256.key')], cwd=work,
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True)
    r = reader(srv.stdout)
    if not r.wait_for('ACCEPT'):
        srv.kill()
        return None, r.text
    c = subprocess.Popen([*peer, 'client', '--port', str(port), '--anchor', path('ca.der'),
                          '--wait-for', wait_for], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    if r.wait_for('CIPHER is'):
        for line in commands:
            srv.stdin.write(line + '\n')
            srv.stdin.flush()
            time.sleep(0.2)
    try:
        out, _ = c.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        c.kill()
        out, _ = c.communicate()
    srv.kill()
    srv.wait()
    return (c.returncode, summaries(out, 'client')), out + r.text[-600:]


res, text = s_server_commands(('K', 'after the update'), 'after the update')
check('s_server KeyUpdate with update_requested: the vtr client answers it',
      res and res[0] == 0 and res[1] and int(res[1][0]['key_updates_received']) >= 1 and
      int(res[1][0]['key_updates_sent']) >= 1, text)

res, text = against_s_server('p256', '-keymatexport', 'EXPORTER-vtr-interop',
                             '-keymatexportlen', '32', full=True, rev=False,
                             client_opts=('--no-data',))
m = re.search(r'Keying material: ([0-9A-F]+)', text)
check('vtr client exporter (RFC 8446 7.5) equals s_server\'s',
      res and res[0] == 0 and m is not None and res[1][0]['exporter'] == m.group(1), text)

res, text = against_s_server('p256', client_opts=('--host', 'wrong.test'))
check('vtr client refuses a certificate for another name',
      res and res[0] != 0 and res[1][0]['alert'] == '42' and res[1][0]['from_peer'] == '0', text)

shutil.rmtree(work, ignore_errors=True)
if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all interop checks passed')
