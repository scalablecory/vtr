"""What hello_web's tests check of the certificate the host made at start (web::https{},
decision 0108 items 18 and 19), on Linux and on QEMU:

- the console's two lines (web_host::self_signed: printed by each host; change both),
  "certificate: self-signed, sha256 fingerprint AB:CD:..." and "certificate: key pin
  sha256//...", the last of each taken (a reissue prints them again);
- the certificate the server sends has that fingerprint (SHA-256 of its DER);
- it verifies as its own root for the address the client connects to (its iPAddress
  subjectAltName, IPv4 or IPv6), in Python's ssl and in curl;
- curl pinning the key (--pinnedpubkey) gets the same answers over HTTP/1.1 and HTTP/2
  (ALPN), and /cert serves both lines' values;
- curl POSTs hello.cpp's JSON items the same way (check_post).
"""
import hashlib
import json
import os
import re
import socket
import ssl
import subprocess

FINGERPRINT = re.compile(r'certificate: self-signed, sha256 fingerprint ((?:[0-9A-F]{2}:){31}[0-9A-F]{2})')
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


def curl(host, port, path, version, cafile, pin, timeout=20):
    """(status, body, HTTP version) of curl's GET over HTTPS with VERSION ('--http1.1' or
    '--http2'), the certificate verified against CAFILE for HOST (an IPv6 address in
    brackets) and its key pinned to PIN; or (None, error, None)."""
    marker = '\n--vtr-status '
    cmd = ['curl', '-sS', '-g', version, '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
           '--max-time', str(timeout), '-w', marker + '%{http_code} %{http_version}',
           'https://%s:%d%s' % (host, port, path)]
    run = subprocess.run(cmd, capture_output=True, text=True)
    if run.returncode != 0 or marker not in run.stdout:
        return None, (run.stderr or run.stdout).strip(), None
    body, _, tail = run.stdout.rpartition(marker)
    code, http_version = tail.split()
    return int(code), body, http_version


def check_curl(host, port, checks, cafile, pin, log):
    """Each (path, status, body) of CHECKS through curl over HTTP/1.1 and HTTP/2, and /cert:
    a problem string, or None."""
    for version, wanted in (('--http1.1', '1.1'), ('--http2', '2')):
        for path, status, body in checks:
            got = curl(host, port, path, version, cafile, pin)
            if got[0] != status or (body is not None and got[1] != body):
                return 'curl %s GET %s: %r, wanted %r %r' % (version, path, got[:2], status, body)
            if got[2] != wanted:
                return 'curl %s GET %s: HTTP/%s, wanted HTTP/%s' % (version, path, got[2], wanted)
            log('GET %s %d (curl %s, pinned)' % (path, status, version))
    return None


def curl_post(host, port, version, cafile, pin, body, content_type, timeout=20):
    """(status, body, Content-Type) of curl's POST /items over HTTPS with VERSION, as
    curl() pins and verifies; or (None, error, None)."""
    marker = '\n--vtr-status '
    cmd = ['curl', '-sS', '-g', version, '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
           '--max-time', str(timeout), '-H', 'Content-Type: ' + content_type,
           '--data-binary', body, '-w', marker + '%{http_code} %{content_type}',
           'https://%s:%d/items' % (host, port)]
    run = subprocess.run(cmd, capture_output=True, text=True)
    if run.returncode != 0 or marker not in run.stdout:
        return None, (run.stderr or run.stdout).strip(), None
    answer, _, tail = run.stdout.rpartition(marker)
    code, _, kind = tail.partition(' ')
    return int(code), answer, kind


def check_post(host, port, cafile, pin, log, get=None):
    """POST /items through curl over HTTP/1.1 and HTTP/2 (hello.cpp's JSON binding, decision
    0108 items 1 to 7): each a 201 with the item and the id it was given (read back by
    GET(path), when given, which returns (status, body, ...)); then a body of the wrong
    type is a 400 problem naming /name, and a text body 415, neither kept. Each POST that
    succeeds takes one of hello.cpp's free slots. A problem string, or None."""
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


def h2_load(host, port, cafile, pin, timeout=20):
    """curl over HTTP/2: eight GETs of / multiplexed on one connection, then three POSTs
    with a 2,000-octet body to / on another (answered whatever the table says, but each
    body is gathered first). A problem string, or None."""
    base = ['curl', '-sS', '--http2', '--tlsv1.3', '--cacert', cafile, '--pinnedpubkey', pin,
            '--max-time', str(timeout), '-w', '%{http_code} %{http_version}\n']
    url = 'https://%s:%d/' % (host, port)
    runs = [('GET', base + ['--parallel'] + ['-o', os.devnull, url] * 8, 8),
            ('POST', base + ['--data-binary', 'x' * 2000] + ['-o', os.devnull, url] * 3, 3)]
    for method, cmd, count in runs:
        run = subprocess.run(cmd, capture_output=True, text=True)
        lines = run.stdout.split()
        answered = list(zip(lines[0::2], lines[1::2]))
        if (run.returncode != 0 or len(answered) != count or
                any(code == '000' or version != '2' for code, version in answered)):
            return 'curl HTTP/2 %s x%d: %r %r' % (method, count, run.stdout, run.stderr.strip())
    return None


def check_cert_route(fingerprint, pin, get):
    """GET /cert (GET(path) gives (status, body, ...)): a problem string, or None."""
    got = get('/cert')
    wanted = 'sha256 %s\npin %s\n' % (fingerprint, pin)
    if got[0] != 200 or got[1] != wanted:
        return 'GET /cert: %r, wanted 200 %r' % (got[:2], wanted)
    return None
