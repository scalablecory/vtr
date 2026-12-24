#!/usr/bin/env python3
"""testssl.sh (decision 0089) against the HTTPS composition (`https serve`, ECDSA P-256,
two tickets per handshake). Every finding must be OK or INFO, except the ones listed
below with the reason (a feature outside decision 0045 or 0046, or a property of the
example rather than of TLS); the reasons that applied are printed. The certificate chain
is made fresh by openssl and its CA passed to testssl.sh (--add-ca), so the chain of
trust is checked, not excused.

testssl.sh: $VTR_TESTSSL, or the newest ~/.local/opt/testssl-*/testssl.sh (made by
tools/interop/fetch-testssl.sh). Without it, or without openssl: exit 77, a skip, never
a pass.

Usage: testssl_test.py HTTPS [1|2] (1: protocols, suites, forward secrecy, preferences,
the certificate and the HTTP headers; 2: vulnerabilities, each suite and the client
simulations; neither: a whole scan with its grade). ctest runs the two parts in
parallel, each under a minute."""
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import time
from validation_scope import testssl_selection

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools',
                                'netns'))
import run_dir  # noqa: E402

SKIP = 77
https = sys.argv[1]
checks = testssl_selection(sys.argv[2:])
if sys.argv[-2:] == ['--scope', 'm5']:
    print('NOT RUN (deferred to M6): https_testssl_2: -U')
openssl = shutil.which('openssl')
roots = [os.environ.get('VTR_TESTSSL', '')] + sorted(
    glob.glob(os.path.expanduser('~/.local/opt/testssl-*')), reverse=True)
root = next((r for r in roots if r and os.path.exists(os.path.join(r, 'testssl.sh'))), None)
if not openssl or not root:
    print('needs openssl and testssl.sh (tools/interop/fetch-testssl.sh, or VTR_TESTSSL)')
    sys.exit(SKIP)
print('testssl.sh at ' + root)

# id regex -> (the severity it may have, the reason).
EXPECTED = {
    r'^engine_problem$': ('WARN', "testssl.sh's own openssl has no GOST engine (client side)"),
    r'^NPN$': ('WARN', 'NPN does not exist in TLS 1.3; testssl.sh warns it cannot test it'),
    r'^FS_KEMs$': ('LOW', 'no post-quantum KEM: groups are X25519, P-256 and P-384 '
                   '(decision 0045)'),
    r'^cert_revocation$': ('HIGH', 'no CRL or OCSP URI in the test certificate; revocation '
                           'is outside decision 0046'),
    r'^DNS_CAArecord$': ('LOW', 'localhost has no DNS CAA record'),
    r'^HSTS$': ('LOW', 'the example serves no Strict-Transport-Security header (HTTP, '
                'not TLS)'),
    r'^security_headers$': ('MEDIUM', 'the example serves no HTTP security headers (HTTP, '
                            'not TLS)'),
}

work = run_dir.make('testssl')


def run(*args):
    return subprocess.run([openssl, *args], cwd=work, capture_output=True, text=True, check=True)


def path(name):
    return os.path.join(work, name)


with open(path('x509.cnf'), 'w') as f:
    f.write('''[req]
distinguished_name = dn
prompt = no
[dn]
CN = vtr testssl ca
[ca]
basicConstraints = critical,CA:TRUE
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
[leaf]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = serverAuth
subjectAltName = DNS:localhost
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid
''')
run('req', '-x509', '-config', 'x509.cnf', '-extensions', 'ca', '-newkey', 'ec', '-pkeyopt',
    'ec_paramgen_curve:P-256', '-nodes', '-keyout', 'ca.key', '-out', 'ca.pem', '-days', '2')
run('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', 'leaf.key')
run('req', '-new', '-config', 'x509.cnf', '-key', 'leaf.key', '-subj', '/CN=localhost', '-out',
    'leaf.csr')
run('x509', '-req', '-in', 'leaf.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-CAcreateserial',
    '-days', '1', '-extfile', 'x509.cnf', '-extensions', 'leaf', '-out', 'leaf.pem')
run('x509', '-in', 'leaf.pem', '-outform', 'der', '-out', 'leaf.der')
text = run('pkey', '-in', 'leaf.key', '-text', '-noout').stdout
m = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
raw = bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
raw = raw[-32:] if len(raw) >= 32 else b'\0' * (32 - len(raw)) + raw
with open(path('leaf.raw'), 'wb') as f:
    f.write(raw)

log = open(path('https.out'), 'w+')
server = subprocess.Popen([https, 'serve', '--chain', path('leaf.der'), '--key-file',
                           path('leaf.raw'), '--connections', '1000000', '--tickets', '2'],
                          stdout=log, stderr=subprocess.STDOUT, text=True)
port = None
end = time.time() + 10
while port is None and time.time() < end and server.poll() is None:
    log.seek(0)
    first = log.readline()
    if first.endswith('\n'):
        port = int(first)
    else:
        time.sleep(0.05)
if port is None:
    server.kill()
    raise SystemExit('https serve did not start')

t0 = time.time()
report = path('testssl.json')
r = subprocess.run([os.path.join(root, 'testssl.sh'), *checks, '--color', '0', '--quiet',
                    '--warnings', 'off', '--add-ca', path('ca.pem'), '--jsonfile-pretty', report,
                    '--ip', '127.0.0.1', 'localhost:%d' % port],
                   capture_output=True, text=True, timeout=900, cwd=work)
server.terminate()
try:
    server.wait(timeout=10)
except subprocess.TimeoutExpired:
    server.kill()

if not os.path.exists(report):
    print('testssl.sh wrote no report (exit %d)\n%s' % (r.returncode,
                                                        (r.stdout + r.stderr)[-1500:]))
    sys.exit(1)
with open(report) as f:
    doc = json.load(f)
findings = []
for entry in doc.get('scanResult', []):
    if 'id' in entry:
        findings.append(('', entry))
    for section, items in entry.items():
        if isinstance(items, list):
            findings += [(section, e) for e in items if isinstance(e, dict) and 'id' in e]

unexpected, reasons = [], set()
for section, e in findings:
    if e.get('severity') in ('OK', 'INFO'):
        continue
    rule = next((v for rx, v in EXPECTED.items() if re.search(rx, e['id'])), None)
    if rule and rule[0] == e['severity']:
        reasons.add('%s %s: %s' % (e['severity'], e['id'], rule[1]))
    else:
        unexpected.append('%s %s %s: %s' % (section, e['id'], e['severity'], e['finding'][:200]))

def finding(ident):
    return next((e['finding'] for _, e in findings if e['id'] == ident), '?')

print('testssl.sh %s, %d findings in %.0f s' % (doc.get('version', '?'), len(findings),
                                                time.time() - t0))
for ident in ('TLS1_3', 'TLS1_2', 'overall_grade', 'cert_chain_of_trust', 'FS_ECDHE_curves'):
    print('  %s: %s' % (ident, finding(ident)))
for why in sorted(reasons):
    print('  listed: ' + why)
if unexpected:
    print('%d findings not OK and not listed:' % len(unexpected))
    for u in unexpected:
        print('  ' + u)
    sys.exit(1)
print('testssl.sh: every finding OK, INFO or listed')
