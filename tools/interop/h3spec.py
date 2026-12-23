#!/usr/bin/env python3
"""h3spec (decision 0220) against a vtr QUIC server: one of its groups of cases, "QUIC
servers" (RFC 9000 and 9001) or "HTTP/3 servers" (RFC 9114 and 9204), each case's verdict
read from h3spec's output and judged against the findings this file lists.

The binary is the pinned 0.1.15 release (tools/interop/fetch-h3spec.sh): at $VTR_H3SPEC,
else ~/.local/opt/h3spec-0.1.15/h3spec. One with another SHA-256 is refused (exit 1); an
absent one is a skip (exit 77, never a pass).

A run passes when every case h3spec ran passed, except the cases FINDINGS names (each one
an RFC reading backs; each must still fail: one that passes is reported, so the list is
removed from), and every pending case is one SKIPS names. h3spec waits two seconds for each
answer, so a case that fails by timeout costs that much.

Targets:
  quic-hq BINARY      quic_hq serve on 127.0.0.1, its port its first line, over a
                      self-signed P-256 certificate made here (openssl; h3spec runs with -n)
  hello-web BINARY    the Linux web host's hello_web in an unprivileged network namespace,
                      HTTPS and HTTP/3 on 8443 with 64 QUIC connections (--h3-connections)

usage: h3spec.py {quic|http3} {quic-hq|hello-web} BINARY"""
import hashlib
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))

VERSION = '0.1.15'
SHA256 = 'c3c5f497153f4ba81f82023791ba7f9a4bc46d4141211e614196f141c5996830'
DEFAULT = os.path.expanduser('~/.local/opt/h3spec-%s/h3spec' % VERSION)
SKIP = 77
GROUPS = {'quic': 'QUIC servers', 'http3': 'HTTP/3 servers'}

# Cases vtr fails where an RFC reading backs what vtr does (each listed as a finding in
# plan/phase-11-http2-http3.md under the h3spec item: change both).
FINDINGS = {
    'MUST send unexpected_message TLS alert if KeyUpdate in Handshake is received [TLS 6]':
        'RFC 9001 4.1.3: the KeyUpdate follows the client Finished in the Handshake flow, '
        'data TLS has not consumed when it gives the 1-RTT keys, which MUST be '
        'PROTOCOL_VIOLATION; vtr closes with PROTOCOL_VIOLATION (RFC 9000 11: a generic '
        'code can always be used). A KeyUpdate at 1-RTT gets 0x010a.',
    'treats a repeated setting identifier as an error whatever its value [HTTP/3 7.2.4]':
        'RFC 9114 7.2.4: the sender MUST NOT repeat an identifier; the receiver MAY treat '
        'it as H3_SETTINGS_ERROR. vtr refuses a repeated known identifier and ignores '
        'unknown ones, as 7.2.4.1 says of unknown settings.',
    'MUST NOT buffer an over-long frame on a control stream [HTTP/3 7.1]':
        'RFC 9114 7.1: a payload with bytes after its fields MUST be H3_FRAME_ERROR (8.1: '
        '"an invalid size"); a GOAWAY holds one integer, so its 1 GiB length is that, and '
        'vtr sends H3_FRAME_ERROR before reading on; h3spec wants H3_EXCESSIVE_LOAD, which '
        '10.5 makes a MAY for suspicious activity.',
}

# Pending cases and why each is not run.
SKIPS = {
    'MUST send PROTOCOL_VIOLATION if CRYPTO in 0-RTT is received [TLS 8.3]':
        'vtr accepts no 0-RTT (RFC 8446 4.2.10 lets a server refuse early data), so h3spec '
        'cannot send it',
}

RESULT = re.compile(r'^  (?P<name>\S.*) \[(?P<mark>✔|✘|‐)\]$')
GROUP = re.compile(r'^(?P<group>\S.*\S)$')
SUMMARY = re.compile(r'^(?P<examples>\d+) examples?, (?P<failures>\d+) failures?'
                     r'(?:, (?P<pending>\d+) pending)?$')
MARKS = {'✔': 'pass', '✘': 'fail', '‐': 'skip'}


def parse(text):
    """h3spec's output as {(group, case): 'pass' | 'fail' | 'skip'}. Raises ValueError when
    the summary line is missing or disagrees with the cases read (h3spec stopped early, or
    its format changed)."""
    results = {}
    group = None
    summary = None
    for line in text.splitlines():
        m = RESULT.match(line)
        if m:
            if group is None:
                raise ValueError('a case before any group: %r' % line)
            results[(group, m.group('name'))] = MARKS[m.group('mark')]
            continue
        m = SUMMARY.match(line)
        if m:
            summary = m
            continue
        if line.startswith((' ', 'Failures:', 'Randomized', 'Finished', 'To rerun')):
            continue
        m = GROUP.match(line)
        if m:
            group = m.group('group')
    if summary is None:
        raise ValueError('no summary line: h3spec did not finish')
    counts = {v: sum(1 for r in results.values() if r == v) for v in MARKS.values()}
    want = (int(summary.group('examples')), int(summary.group('failures')),
            int(summary.group('pending') or 0))
    have = (len(results), counts['fail'], counts['skip'])
    if want != have:
        raise ValueError('summary %d examples, %d failures, %d pending, but read %d, %d, %d'
                         % (want + have))
    return results


def judge(results, findings=None, skips=None):
    """The problems with a run's `results` (parse's): a failure not in `findings`, a finding
    that passed, a pending case not in `skips`, or no case passed at all."""
    findings = FINDINGS if findings is None else findings
    skips = SKIPS if skips is None else skips
    problems = []
    for (group, name), verdict in sorted(results.items()):
        if verdict == 'fail' and name not in findings:
            problems.append('failed: %s / %s' % (group, name))
        elif verdict == 'pass' and name in findings:
            problems.append('passes now (remove it from FINDINGS and the plan): %s / %s'
                            % (group, name))
        elif verdict == 'skip' and name not in skips:
            problems.append('pending: %s / %s' % (group, name))
    if not any(v == 'pass' for v in results.values()):
        problems.append('no case passed')
    return problems


def pinned_binary(environ=None):
    """The h3spec to run: None when absent; exits 1 when its SHA-256 is not the pin's."""
    environ = os.environ if environ is None else environ
    path = environ.get('VTR_H3SPEC') or DEFAULT
    if not os.path.exists(path):
        return None
    with open(path, 'rb') as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    if digest != SHA256:
        print('h3spec at %s is not the pinned %s binary (sha256 %s)' % (path, VERSION, digest))
        sys.exit(1)
    return path


def self_signed(work):
    """A P-256 certificate (DER) and its raw 32-byte private key in `work`, for quic_hq."""
    def openssl(*args):
        return subprocess.run(['openssl', *args], cwd=work, check=True, capture_output=True,
                              text=True)
    openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
            '-keyout', 'leaf.key', '-out', 'leaf.pem', '-days', '1', '-subj', '/CN=server.test',
            '-addext', 'subjectAltName=DNS:server.test')
    openssl('x509', '-in', 'leaf.pem', '-outform', 'der', '-out', 'leaf.der')
    text = openssl('pkey', '-in', 'leaf.key', '-text', '-noout').stdout
    m = re.search(r'priv:\s*\n((?:\s+[0-9a-f:]+\n)+)', text)
    raw = bytes.fromhex(re.sub(r'[\s:]', '', m.group(1)))
    with open(os.path.join(work, 'leaf.raw'), 'wb') as f:
        f.write((b'\0' * (32 - len(raw)) + raw)[-32:])
    return os.path.join(work, 'leaf.der'), os.path.join(work, 'leaf.raw')


def start(target, binary, work):
    """Starts the server: (process, port)."""
    if target == 'quic-hq':
        chain, key = self_signed(work)
        p = subprocess.Popen([binary, 'serve', '--chain', chain, '--key-file', key,
                              '--connections', '100000'],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return p, int(p.stdout.readline())
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    p = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443',
                          '--h3-connections', '64'],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    deadline = time.monotonic() + 20
    for line in p.stdout:
        if line.startswith('serving on h3://127.0.0.1:8443/'):
            return p, 8443
        if time.monotonic() > deadline:
            break
    p.kill()
    raise SystemExit('hello_web printed no h3 serving line')


def main(argv):
    if len(argv) != 4 or argv[1] not in GROUPS or argv[2] not in ('quic-hq', 'hello-web'):
        print(__doc__)
        return 2
    group, target, binary = GROUPS[argv[1]], argv[2], argv[3]
    if target == 'hello-web':
        sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
        import netns  # noqa: E402 (the namespace helper, from the tree)
        netns.reexec_in_netns()
    h3spec = pinned_binary()
    if h3spec is None:
        print('SKIP: h3spec %s is not installed (tools/interop/fetch-h3spec.sh)' % VERSION)
        return SKIP
    with tempfile.TemporaryDirectory() as work:
        srv, port = start(target, binary, work)
        try:
            began = time.monotonic()
            r = subprocess.run([h3spec, '-n', '-m', group, '127.0.0.1', str(port)],
                               capture_output=True, text=True, timeout=120)
            took = time.monotonic() - began
        finally:
            srv.kill()
            srv.wait()
    results = parse(r.stdout + r.stderr)
    ran = {k: v for k, v in results.items() if k[0] == group}
    counts = {v: sum(1 for x in ran.values() if x == v) for v in ('pass', 'fail', 'skip')}
    print('h3spec %s, %s: %d passed, %d failed, %d pending in %.1f s'
          % (VERSION, group, counts['pass'], counts['fail'], counts['skip'], took))
    for (_, name), verdict in sorted(ran.items()):
        if verdict == 'fail' and name in FINDINGS:
            print('finding: %s (%s)' % (name, FINDINGS[name]))
    problems = judge(ran)
    for p in problems:
        print('FAIL ' + p)
    if problems:
        start_of = r.stdout.find('Failures:')
        print(r.stdout[start_of:][:6000] if start_of >= 0 else r.stdout[-3000:])
        return 1
    print('h3spec ok')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
