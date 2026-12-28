#!/usr/bin/env python3
"""tlsfuzzer (decision 0089) against the TLS 1.3 server: the HTTPS composition (`https
serve`, ECDSA P-256, two tickets per handshake) for the general scripts, and
tls_interop_peer for what needs another key (P-384, Ed25519) or an echo server. Each
script's probes must pass, except the ones listed below with the reason they cannot
(a feature outside decision 0045, or a limit of decision 0047); the reasons that applied
are printed with each script's line. Certificates are made fresh by openssl.

tlsfuzzer: $VTR_TLSFUZZER, or the newest ~/.local/opt/tlsfuzzer-* (made by
tools/interop/fetch-tlsfuzzer.sh): its venv's bin/python and the source in src/. Without
it, or without openssl: exit 77, a skip, never a pass.

Usage: tlsfuzzer_test.py HTTPS [N/M | SCRIPT...] (default: every script below; N/M:
the Nth of M parts, so that ctest runs them in parallel, each under a minute), with
tls_interop_peer's path in $VTR_TLS_INTEROP_PEER."""
import ast
import glob
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from validation_scope import selected, tls_selection

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', '..', 'tools', 'netns'))
import run_dir  # noqa: E402

SKIP = 77
https = sys.argv[1]
peer = os.environ.get('VTR_TLS_INTEROP_PEER', '')
only, part, scoped = tls_selection(sys.argv[2:])
if scoped:
    print('NOT RUN (deferred to M6): test-tls13-minerva')
if not os.path.exists(peer):
    raise SystemExit('VTR_TLS_INTEROP_PEER does not name tls_interop_peer')
openssl = shutil.which('openssl')
roots = [os.environ.get('VTR_TLSFUZZER', '')] + sorted(
    glob.glob(os.path.expanduser('~/.local/opt/tlsfuzzer-*')), reverse=True)
root = next((r for r in roots if r and os.path.exists(os.path.join(r, 'src', 'scripts'))),
            None)
if not openssl or not root:
    print('needs openssl and tlsfuzzer (tools/interop/fetch-tlsfuzzer.sh, or VTR_TLSFUZZER)')
    sys.exit(SKIP)
python = os.path.join(root, 'bin', 'python')
print('tlsfuzzer at ' + root)

# Reasons a probe may fail. Every probe named in a script's list fails for this reason.
NO_GROUP = 'group outside decision 0045 (X25519, P-256, P-384): no common group'
OTHER_GROUPS = r'x448|secp521r1|ffdhe|brainpool'  # the scripts sample which ones run
NO_SUITE = 'cipher suite outside decision 0045 (AES-GCM, ChaCha20-Poly1305)'
TLS12 = 'TLS 1.2 and older are outside decision 0045: protocol_version'
STORAGE = ('a handshake message larger than the 16 KiB reassembly storage (decision 0047): ' +
           'illegal_parameter (tlsfuzzer may still be sending it when the server closes)')
STORE = 16384
# The least the rest of a tlsfuzzer ClientHello takes: header 4, version 2, random 32,
# session ID 33, suites 6, compression 2, extensions length 2, an X25519 key_share 42,
# supported_versions 7, supported_groups 8, signature_algorithms 8.
HELLO_REST = 146


def over(pattern, size, rest=HELLO_REST):
    """A probe whose name matches `pattern` and whose message, by `size` of the match's
    groups and `rest`, is over the reassembly storage. The scripts sample their probes,
    so which ones run differs from run to run; the size, not the name, decides."""
    def test(p):
        m = re.search(pattern, p)
        return m is not None and size(*m.groups()) + rest > STORE
    return test


# Unassigned groups the unrecognised-groups script lists: 221 from the EC range, 246
# from the FFDHE range; a share is 4 bytes and its key_exchange.
UNKNOWN_GROUPS = {'EC': 221, 'FFDHE': 246}
shares_over = over(r'unknown (?:key_share|groups|supported_groups) from (EC|FFDHE) range, '
                   r'key_share of size (\d+)',
                   lambda rng, n: UNKNOWN_GROUPS[rng] * (4 + int(n)))
schemes_over = over(r'^(?:tolerance |duplicated )?(\d+) '
                    r'(?:invalid schemes|methods|non-rsa schemes)',
                    lambda n: 2 * int(n))
padding_over = over(r'pad_left (\d+), pad_right (\d+)', lambda l, r: int(l) + int(r), 4 + 32)
# Unassigned extensions by ID range: 4 bytes each when empty; a random payload is 0 to 64
# bytes, 32 expected (a thousand of them are never under 16 KiB together).
empty_ext_over = over(r'empty unassigned extensions, ids in range from (\d+) to (\d+)',
                      lambda a, b: 4 * (int(b) - int(a) + 1))
random_ext_over = over(r'random payload, ids in range from (\d+) to (\d+)',
                       lambda a, b: 36 * (int(b) - int(a) + 1))
hrr_ext_over = over(r'unassigned extensions, ext_ids in range from (\d+) to (\d+)',
                    lambda a, b: 4 * (int(b) - int(a) + 1))
EMPTY_SHARE = ('an empty key_exchange breaks key_exchange<1..2^16-1> (RFC 8446 4.2.8): ' +
               'decode_error, as OpenSSL answers (tlsfuzzer expects illegal_parameter)')
NO_MODES = ('no tickets for a client that lists no psk_dhe_ke, the only mode the server ' +
            'resumes with (RFC 8446 4.2.9: SHOULD NOT send tickets it cannot use)')
# The error a probe listed for a reason must end on: the listing holds only while the
# server fails it the same way.
MUST_SAY = {STORAGE: r'illegal_parameter|ValueError|BrokenPipeError|ConnectionResetError',
            TLS12: r'protocol_version',
            NO_MODES: r'ApplicationData'}

# (script, server, arguments, [(probe regex, reason)]). Servers: 'https' (the
# composition, P-256), 'p384' and 'ed25519' (tls_interop_peer --echo with that key),
# 'echo' (tls_interop_peer --echo, P-256).
SCRIPTS = [
    ('test-tls13-conversation', 'https', [], []),
    ('test-tls13-ccs', 'https', [], []),
    ('test-tls13-0rtt-garbage', 'https', [], [(r'downgrade to TLS 1\.2', TLS12)]),
    ('test-tls13-connection-abort', 'https', [], [(r'^After NewSessionTicket$', NO_MODES)]),
    ('test-tls13-count-tickets', 'https', ['-t', '2'], []),
    ('test-tls13-crfg-curves', 'https', [],
     [(OTHER_GROUPS, NO_GROUP), (r'^empty x25519 key share$', EMPTY_SHARE)]),
    ('test-tls13-dhe-shared-secret-padding', 'https', [], [(OTHER_GROUPS, NO_GROUP)]),
    ('test-tls13-ecdhe-curves', 'https', [], [(OTHER_GROUPS, NO_GROUP)]),
    ('test-tls13-ecdsa-support', 'https', [],
     [(r'brainpool|secp521r1', 'signature scheme outside decision 0045'),
      (r'secp384r1', 'the P-256 key signs only ecdsa_secp256r1_sha256 (the p384 run covers it)')]),
    ('test-tls13-ecdsa-support', 'p384', [],
     [(r'brainpool|secp521r1', 'signature scheme outside decision 0045'),
      (r'secp256r1', 'the P-384 key signs only ecdsa_secp384r1_sha384')]),
    ('test-tls13-eddsa', 'ed25519', [], [(r'ed448', 'Ed448 is outside decision 0045'),
                                         (r'ecdsa_secp256r1_sha256 only',
                                          'the Ed25519 key cannot sign ECDSA: handshake_failure')]),
    ('test-tls13-empty-alert', 'https', [], []),
    ('test-tls13-finished', 'https', [], [(padding_over, STORAGE)]),
    ('test-tls13-finished-plaintext', 'https', [], []),
    ('test-tls13-hrr', 'https', [], []),
    ('test-tls13-invalid-ciphers', 'https', [], []),
    ('test-tls13-keyshare-omitted', 'https', [], []),
    ('test-tls13-keyupdate', 'https', ['--coalescing'], []),  # one answer while silent (4.6.3)
    ('test-tls13-keyupdate-from-server', 'https', [],
     [(r'post-handshake KeyUpdate msg from server',
       'needs a server that sends a KeyUpdate on "GET /keyupdate"; tls_interop has the '
       'server ask for one (s_client answers)')]),
    ('test-tls13-large-number-of-extensions', 'https', [],
     [(empty_ext_over, STORAGE), (random_ext_over, STORAGE)]),
    ('test-tls13-legacy-version', 'https', [], []),
    ('test-tls13-lengths', 'echo', ['-n', '40'], []),
    ('test-tls13-minerva', 'https', [], []),
    ('test-tls13-multiple-ccs-messages', 'https', [], []),
    ('test-tls13-nociphers', 'https', [], []),
    ('test-tls13-no-unknown-groups', 'https', ['--groups', 'x25519,secp256r1,secp384r1'], []),
    ('test-tls13-obsolete-curves', 'https', ['--relaxed', '-a', 'handshake_failure'],
     [(r'^(secp521r1|x448) in supported_groups and key_share$', NO_GROUP)]),
    ('test-tls13-pkcs-signature', 'https', [], []),
    ('test-tls13-record-layer-limits', 'https', [], []),
    ('test-tls13-record-padding', 'https', [], []),
    ('test-tls13-serverhello-random', 'https', [], [(OTHER_GROUPS, NO_GROUP)]),
    ('test-tls13-session-resumption', 'https', [],
     [(r'TLS 1\.2', TLS12), (r'PSK_ONLY', NO_MODES)]),
    ('test-tls13-shuffled-extentions', 'https', [],
     [(hrr_ext_over, STORAGE)]),
    ('test-tls13-signature-algorithms', 'https', [], [(schemes_over, STORAGE)]),
    ('test-tls13-symetric-ciphers', 'https', [], [(r'CCM', NO_SUITE)]),
    ('test-tls13-unencrypted-alert', 'https', [], []),
    ('test-tls13-unrecognised-groups', 'https', [],
     [(r'ffdhe2048', NO_GROUP), (shares_over, STORAGE)]),
    ('test-tls13-version-negotiation', 'https', [],
     [(r'to 1\.[0-2]|in client hello legacy field', TLS12)]),
    ('test-tls13-zero-content-type', 'https', [], []),
    ('test-tls13-zero-length-data', 'https', [], []),
]

# The slowest scripts (5 to 25 s each), placed so the three parts take about as long; the
# others go by their index.
HEAVY = {'test-tls13-signature-algorithms': 0, 'test-tls13-serverhello-random': 1,
         'test-tls13-lengths': 2, 'test-tls13-connection-abort': 2}

# Probes not run (-e), with the reason: they would wait out tlsfuzzer's timeout.
CCS = ('RFC 8446 5: every change_cipher_spec 0x01 between the first ClientHello and the ' +
       'Finished is dropped ("MUST simply drop it"); tlsfuzzer expects the second refused. ' +
       'The handshake deadline bounds a flood.')
EXCLUDE = {
    'test-tls13-multiple-ccs-messages': [
        ('multiple CCS Messages in one TCP packet', CCS),
        ('CH and multiple CCS Messages in one TCP packet', CCS),
        ('second CCS before client finished', CCS)],
}

work = run_dir.make('tlsfuzzer')


def run(*args):
    return subprocess.run([openssl, *args], cwd=work, capture_output=True, text=True, check=True)


def path(name):
    return os.path.join(work, name)


with open(path('x509.cnf'), 'w') as f:
    f.write('''[req]
distinguished_name = dn
prompt = no
[dn]
CN = vtr tlsfuzzer ca
[ca]
basicConstraints = critical,CA:TRUE
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
[leaf]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = serverAuth
subjectAltName = DNS:localhost,DNS:server.test
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
''')
run('req', '-x509', '-config', 'x509.cnf', '-extensions', 'ca', '-newkey', 'ec', '-pkeyopt',
    'ec_paramgen_curve:P-256', '-nodes', '-keyout', 'ca.key', '-out', 'ca.pem', '-days', '2')
KEYS = {'p256': (['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256'], 32),
        'p384': (['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-384'], 48),
        'ed25519': (['-algorithm', 'ED25519'], 32)}
secret = {}
for name, (gen, size) in KEYS.items():
    run('genpkey', *gen, '-out', name + '.key')
    run('req', '-new', '-config', 'x509.cnf', '-key', name + '.key', '-subj', '/CN=localhost',
        '-out', name + '.csr')
    run('x509', '-req', '-in', name + '.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key',
        '-CAcreateserial', '-days', '1', '-extfile', 'x509.cnf', '-extensions', 'leaf', '-out',
        name + '.pem')
    run('x509', '-in', name + '.pem', '-outform', 'der', '-out', name + '.der')
    text = run('pkey', '-in', name + '.key', '-text', '-noout').stdout
    m = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
    raw = bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
    secret[name] = raw[-size:] if len(raw) >= size else b'\0' * (size - len(raw)) + raw
with open(path('p256.raw'), 'wb') as f:
    f.write(secret['p256'])

servers = {}


def start(kind):
    """The server for `kind`, started once and kept for every script: its port."""
    if kind in servers:
        return servers[kind][1]
    log = open(path(kind + '.out'), 'w+')
    if kind == 'https':
        cmd = [https, 'serve', '--chain', path('p256.der'), '--key-file', path('p256.raw'),
               '--connections', '1000000', '--tickets', '2']
    else:
        key = 'p256' if kind == 'echo' else kind
        cmd = [peer, 'server', '--chain', path(key + '.der'), '--key-type', key, '--key',
               secret[key].hex(), '--connections', '1000000', '--tickets', '2', '--echo']
    p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, text=True)
    end = time.time() + 10
    port = None
    while port is None and time.time() < end and p.poll() is None:
        log.seek(0)
        first = log.readline()
        if first.endswith('\n'):
            port = int(first)
        else:
            time.sleep(0.05)
    if port is None:
        p.kill()
        raise SystemExit('%s did not start' % kind)
    servers[kind] = (p, port, log)
    return port


def probes(text, header):
    m = re.search(r'^' + header + r':\n((?:\t.*\n?)*)', text, re.M)
    return [] if not m else [ast.literal_eval(l.strip()) for l in m.group(1).splitlines()
                             if l.strip()]


failures = []
total_pass = 0
for index, (script, kind, args, allowed) in enumerate(SCRIPTS):
    if not selected(script, index, HEAVY, only, part, scoped):
        continue
    port = start(kind)
    t0 = time.time()
    excluded = EXCLUDE.get(script, [])
    skip = [w for probe, _ in excluded for w in ('-e', probe)]
    r = subprocess.run([python, os.path.join(here, 'tlsfuzzer_run.py'), os.path.join(root, 'src'),
                        script, '-h', '127.0.0.1', '-p', str(port), *args, *skip],
                       capture_output=True, text=True, timeout=600)
    out = r.stdout + r.stderr
    counts = dict(re.findall(r'^(PASS|FAIL|SKIP|XFAIL|XPASS): (\d+)$', out, re.M))
    failed = probes(out, 'FAILED')

    def error_of(p):
        m = re.search('"?' + re.escape(p) +
                      r'"?(?: repeat \d+)? ?\.\.\.\n(?:.*\n){0,80}?(\w*Error: .*)', out)
        return m.group(1) if m else ''

    def matches(rx, p):
        return rx(p) if callable(rx) else re.search(rx, p)

    def listed(p):
        for rx, why in allowed:
            if matches(rx, p):
                return why not in MUST_SAY or re.search(MUST_SAY[why], error_of(p))
        return False

    unexplained = [p for p in failed if not listed(p)]
    reasons = sorted({why for p in failed for rx, why in allowed if matches(rx, p)})
    name = '%s (%s)' % (script, kind)
    if 'PASS' not in counts:
        print('FAIL %s: no summary (exit %d)\n%s' % (name, r.returncode, out[-1500:]))
        failures.append(name)
        continue
    total_pass += int(counts['PASS'])
    line = '%s: %s passed, %d failed as listed (%.1f s)' % (name, counts['PASS'], len(failed),
                                                           time.time() - t0)
    if unexplained:
        print('FAIL ' + line + '; not listed: ' + '; '.join(unexplained[:10]))
        for p in unexplained[:3]:  # the error each one ended on
            print('     %s: %s' % (p, error_of(p)[:300]))
        failures.append(name)
    else:
        print('ok   ' + line)
    for why in reasons:
        print('       listed: ' + why)
    for probe, why in excluded:
        print('       not run: %s: %s' % (probe, why))

for kind, (p, _, log) in servers.items():
    p.send_signal(signal.SIGTERM)
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
    log.close()
if failures:
    print('%d failed: %s' % (len(failures), ', '.join(failures)))
    sys.exit(1)
print('all tlsfuzzer scripts passed (%d probes)' % total_pass)
