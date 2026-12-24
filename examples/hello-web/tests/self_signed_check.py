"""What hello_web's tests check of the certificate the host made at start (web::https{},
decision 0108 items 18 and 19), on Linux and on QEMU:

- the console's two lines (web_host::self_signed: printed by each host; change both),
  "certificate: self-signed, sha256 fingerprint AB:CD:..." and "certificate: key pin
  sha256//...", the last of each taken (a reissue prints them again);
- the certificate the server sends has that fingerprint (SHA-256 of its DER);
- it verifies as its own root for the address the client connects to (its iPAddress
  subjectAltName, IPv4 or IPv6), in Python's ssl and in curl;
- curl pinning the key (--pinnedpubkey) gets the same answers over HTTP/1.1 and HTTP/2
  (ALPN; one curl over every path, on one connection), and /cert serves both lines'
  values;
- curl POSTs hello.cpp's JSON items the same way (check_post).
"""
import hashlib
import json
import os
import re
import socket
import ssl
import subprocess
import tempfile

import log_lines  # beside this file, on the importing test's path

FINGERPRINT = re.compile(
    r'certificate: self-signed, sha256 fingerprint ((?:[0-9A-F]{2}:){31}[0-9A-F]{2})')
PIN = re.compile(r'certificate: key pin (sha256//[A-Za-z0-9+/]{43}=)')


def identity(console):
    """(fingerprint, pin) last printed on CONSOLE, or None."""
    prints = FINGERPRINT.findall(console)
    pins = PIN.findall(console)
    if not prints or not pins:
        return None
    return prints[-1], pins[-1]


def served_certificate(host, port, timeout=20):
    """The DER certificate the server at HOST:PORT sends (not verified)."""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    with socket.create_connection((host, port), timeout=timeout) as raw:
        with ctx.wrap_socket(raw) as s:
            return s.getpeercert(binary_form=True)


def fingerprint_of(der):
    digest = hashlib.sha256(der).hexdigest().upper()
    return ':'.join(digest[i:i + 2] for i in range(0, len(digest), 2))


def trust(host, port, wanted, directory):
    """The server's certificate written as a PEM file in DIRECTORY, and an ssl context
    trusting it alone, once its fingerprint is WANTED: (pem_path, context), or a problem
    string."""
    der = served_certificate(host, port)
    got = fingerprint_of(der)
    if got != wanted:
        return 'the served certificate is %s, the console says %s' % (got, wanted)
    pem = os.path.join(directory, 'self_signed.pem')
    with open(pem, 'w') as f:
        f.write(ssl.DER_cert_to_PEM_cert(der))
    ctx = ssl.create_default_context(cafile=pem)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    return pem, ctx


# The curl runs over HTTP/2 so far, and h2_altsvc.py's connections, each of which must be one
# connection to the server: a host's count of HTTP/2 connections served equals it
# (hello_linux_test's exit line).
h2_runs = 0


def run_curl(cmd):
    """Runs curl's CMD, counting it in h2_runs when it asks for HTTP/2."""
    global h2_runs
    if '--http2' in cmd:
        h2_runs += 1
    return subprocess.run(cmd, capture_output=True, text=True)


def curl(host, port, path, version, cafile, pin, timeout=20):
    """(status, body, HTTP version) of curl's GET over HTTPS with VERSION ('--http1.1' or
    '--http2'), the certificate verified against CAFILE for HOST (an IPv6 address in
    brackets) and its key pinned to PIN; or (None, error, None)."""
    marker = '\n--vtr-status '
    cmd = ['curl', '-sS', '-g', version, '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
           '--max-time', str(timeout), '-w', marker + '%{http_code} %{http_version}',
           'https://%s:%d%s' % (host, port, path)]
    run = run_curl(cmd)
    if run.returncode != 0 or marker not in run.stdout:
        return None, (run.stderr or run.stdout).strip(), None
    body, _, tail = run.stdout.rpartition(marker)
    code, http_version = tail.split()
    return int(code), body, http_version


def curl_h2_all(host, port, paths, cafile, pin, timeout=20):
    """One curl over HTTP/2 GETting every path of PATHS in turn, as curl() pins and
    verifies: ([(status, body, HTTP version), ...], connections curl opened), or
    (None, error)."""
    with tempfile.TemporaryDirectory(prefix='vtr-h2-') as tmp:
        cmd = ['curl', '-sS', '-g', '--http2', '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey',
               pin, '--max-time', str(timeout),
               '-w', '%{http_code} %{http_version} %{num_connects}\n']
        for i, path in enumerate(paths):
            cmd += ['-o', os.path.join(tmp, str(i)), 'https://%s:%d%s' % (host, port, path)]
        run = run_curl(cmd)
        lines = run.stdout.split('\n')[:-1]
        if run.returncode != 0 or len(lines) != len(paths):
            return None, (run.stderr or run.stdout).strip()
        answers, connects = [], 0
        for i, line in enumerate(lines):
            code, version, opened = line.split()
            with open(os.path.join(tmp, str(i)), encoding='utf-8', errors='replace') as f:
                answers.append((int(code), f.read(), version))
            connects += int(opened)
        return answers, connects


def check_curl(host, port, checks, cafile, pin, log):
    """Each (path, status, body) of CHECKS through curl over HTTP/1.1 (one curl each) and
    HTTP/2 (one curl over every path, which must open one connection): a problem string,
    or None."""
    for path, status, body in checks:
        got = curl(host, port, path, '--http1.1', cafile, pin)
        if got[0] != status or (body is not None and got[1] != body):
            return 'curl --http1.1 GET %s: %r, wanted %r %r' % (path, got[:2], status, body)
        if got[2] != '1.1':
            return 'curl --http1.1 GET %s: HTTP/%s, wanted HTTP/1.1' % (path, got[2])
        log('GET %s %d (curl --http1.1, pinned)' % (path, status))
    answers, connects = curl_h2_all(host, port, [path for path, _, _ in checks], cafile, pin)
    if answers is None:
        return 'curl --http2 over %d paths: %s' % (len(checks), connects)
    for (path, status, body), got in zip(checks, answers):
        if got[0] != status or (body is not None and got[1] != body):
            return 'curl --http2 GET %s: %r, wanted %r %r' % (path, got[:2], status, body)
        if got[2] != '2':
            return 'curl --http2 GET %s: HTTP/%s, wanted HTTP/2' % (path, got[2])
        log('GET %s %d (curl --http2, pinned)' % (path, status))
    if connects != 1:
        return 'curl --http2 over %d paths opened %d connections, wanted 1' % (
            len(checks), connects)
    log('%d paths over one HTTP/2 connection (curl --http2)' % len(checks))
    return None


def curl_post(host, port, version, cafile, pin, body, content_type, timeout=20):
    """(status, body, Content-Type) of curl's POST /items over HTTPS with VERSION, as
    curl() pins and verifies; or (None, error, None)."""
    marker = '\n--vtr-status '
    cmd = ['curl', '-sS', '-g', version, '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
           '--max-time', str(timeout), '-H', 'Content-Type: ' + content_type,
           '--data-binary', body, '-w', marker + '%{http_code} %{content_type}',
           'https://%s:%d/items' % (host, port)]
    run = run_curl(cmd)
    if run.returncode != 0 or marker not in run.stdout:
        return None, (run.stderr or run.stdout).strip(), None
    answer, _, tail = run.stdout.rpartition(marker)
    code, _, kind = tail.partition(' ')
    return int(code), answer, kind


BIG_BODY = 60000  # octets of check_post's large item: over three 16 KB connection buffers


def check_post(host, port, cafile, pin, log, get=None):
    """POST /items through curl over HTTP/1.1 and HTTP/2 (hello.cpp's JSON binding, decision
    0108 items 1 to 7): each a 201 with the item and the id it was given (read back by
    GET(path), when given, which returns (status, body, ...)); a BIG_BODY item over each,
    201; then a body of the wrong type is a 400 problem naming /name, and a text body 415,
    neither kept. Each POST that succeeds takes one of hello.cpp's free slots (four of
    its five). A problem string, or None."""
    for version in ('--http1.1', '--http2'):
        name = 'posted over %s' % version[2:]
        got = curl_post(host, port, version, cafile, pin, json.dumps({'name': name}),
                        'application/json')
        if got[0] != 201 or got[2] != 'application/json':
            return 'curl %s POST /items: %r, wanted 201 application/json' % (version, got)
        try:
            item = json.loads(got[1])
        except ValueError:
            return 'curl %s POST /items: %r is not JSON' % (version, got[1])
        if item.get('name') != name or not isinstance(item.get('id'), int) or item['id'] < 3:
            return 'curl %s POST /items: %r, wanted the item with a new id' % (version, item)
        if get is not None:
            back = get('/items/%d' % item['id'])
            if back[0] != 200 or json.loads(back[1]) != item:
                return 'GET /items/%d after the POST: %r, wanted %r' % (item['id'], back[:2], item)
        log('POST /items 201 %s (curl %s, pinned)' % (got[1], version))
    for version in ('--http1.1', '--http2'):
        # Several times a connection buffer, under the server's body limit (64 KiB): the
        # body streams in and the router gathers it into the request's arena.
        name = 'big over %s' % version[2:]
        text = json.dumps({'name': name})
        big = text[:-1] + ' ' * (BIG_BODY - len(text)) + '}'
        got = curl_post(host, port, version, cafile, pin, big, 'application/json')
        if got[0] != 201 or got[2] != 'application/json' or json.loads(got[1]).get('name') != name:
            return 'curl %s POST /items of %d octets: %r, wanted 201' % (version, BIG_BODY, got)
        log('POST /items of %d octets 201 (curl %s, pinned)' % (BIG_BODY, version))
    bad = curl_post(host, port, '--http2', cafile, pin, '{"name":7}', 'application/json')
    wanted = {'title': 'Bad Request', 'status': 400, 'detail': 'value of the wrong type',
              'pointer': '/name'}
    if bad[0] != 400 or bad[2] != 'application/problem+json' or json.loads(bad[1]) != wanted:
        return 'curl POST /items of a bad item: %r, wanted 400 %r' % (bad, wanted)
    log('POST /items 400 %s (curl --http2, pinned)' % bad[1])
    text = curl_post(host, port, '--http1.1', cafile, pin, 'name=x', 'text/plain')
    if text[0] != 415:
        return 'curl POST /items as text/plain: %r, wanted 415' % (text,)
    log('POST /items 415 (curl --http1.1, pinned)')
    return None


H2_LOAD_RUNS = 2  # h2_load's curl runs, each one connection: the handshakes it makes
H2_LOAD_REQUESTS = 8 + 3  # its GETs and POSTs, each logged as an HTTP/2 request


def h2_load(host, port, cafile, pin, timeout=20):
    """curl over HTTP/2: eight GETs of / multiplexed on one connection, then three POSTs
    with a 2,000-octet body to / on another (answered whatever the table says). Each run
    must open exactly one connection: curl's %{num_connects} (new connections per
    transfer) summed over the run is 1. A problem string, or None."""
    base = ['curl', '-sS', '--http2', '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
            '--max-time', str(timeout), '-w', '%{http_code} %{http_version} %{num_connects}\n']
    url = 'https://%s:%d/' % (host, port)
    runs = [('GET', base + ['--parallel'] + ['-o', os.devnull, url] * 8, 8),
            ('POST', base + ['--data-binary', 'x' * 2000] + ['-o', os.devnull, url] * 3, 3)]
    for method, cmd, count in runs:
        run = run_curl(cmd)
        lines = run.stdout.split()
        answered = list(zip(lines[0::3], lines[1::3], lines[2::3]))
        if (run.returncode != 0 or len(answered) != count or
                any(code == '000' or version != '2' for code, version, _ in answered)):
            return 'curl HTTP/2 %s x%d: %r %r' % (method, count, run.stdout, run.stderr.strip())
        connects = sum(int(n) for _, _, n in answered)
        if connects != 1:
            return 'curl HTTP/2 %s x%d opened %d connections, wanted 1: %r' % (
                method, count, connects, run.stdout)
    return None


def check_h2_load_log(lines, after):
    """Why the event log's LINES (undecorated: log_lines.py) after the last one matching the
    regex AFTER (the last request before h2_load) do not show h2_load's runs on one
    connection each: H2_LOAD_RUNS handshakes choosing h2 and H2_LOAD_REQUESTS HTTP/2
    requests, or None."""
    marks = [i for i, line in enumerate(lines) if re.search(after, line)]
    if not marks:
        return 'no log line matching %r before the HTTP/2 load' % after
    tail = lines[marks[-1] + 1:]
    # A handshake's end, its time after it; a request's start (`>`) is not a request line.
    shaken = [line for line in tail
              if re.search(r' I tls  handshake, ALPN h2 ' + log_lines.ELAPSED + '$', line)]
    # Each request line names its peer (the client's address) before the method.
    asked = [line for line in tail if re.search(r' http \S+ (?:GET|POST) / HTTP/2 ', line)]
    if len(shaken) != H2_LOAD_RUNS or len(asked) != H2_LOAD_REQUESTS:
        return ('the HTTP/2 load logged %d handshakes and %d requests, wanted %d and %d:\n%s' %
                (len(shaken), len(asked), H2_LOAD_RUNS, H2_LOAD_REQUESTS, '\n'.join(tail)))
    return None


def check_cert_route(fingerprint, pin, get):
    """GET /cert (GET(path) gives (status, body, ...)): a problem string, or None."""
    got = get('/cert')
    wanted = 'sha256 %s\npin %s\n' % (fingerprint, pin)
    if got[0] != 200 or got[1] != wanted:
        return 'GET /cert: %r, wanted 200 %r' % (got[:2], wanted)
    return None
