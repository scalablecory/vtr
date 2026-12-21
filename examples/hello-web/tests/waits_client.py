"""What a real client sees of hello_web_waits (waits_app.cpp), whose connections wait for
their HTTP buffers (web::buffer_waits, decision 0123): the checks its Linux and QEMU tests
share (waits_linux_test.py, waits_qemu_test.py). The clients alone run the pools out:
an idle connection holds a request buffer, a POST whose body has not come a response buffer.
"""
import json
import socket
import ssl
import subprocess
import time

REQUESTS, RESPONSES = 8, 4  # waits_pages.hpp's buffers of each pool: change both
TIMEOUT = 30                # the hosts' idle_timeout and body_timeout, seconds
EARLY, LATE = 1.0, 5.0      # how far from it an expiry seen from here may be
GREETING = b'Hello from vtr!\n'
GET = b'GET / HTTP/1.1\r\nHost: vtr.local\r\n%s\r\n'
CLOSE = b'Connection: close\r\n'
NOTE = b'{"id":1}'
POST = (b'POST /notes HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n'
        b'Content-Type: application/json\r\nContent-Length: %d\r\n\r\n' % len(NOTE))


class Host:
    """The program under test: its address and ports, and CA, the file its leaf verifies to
    (None: a program that serves HTTP alone)."""

    def __init__(self, address, http, https, ca):
        self.address, self.http, self.https, self.ca = address, http, https, ca
        self.tls = None
        if ca:
            self.tls = ssl.create_default_context(cafile=ca)
            self.tls.minimum_version = ssl.TLSVersion.TLSv1_3

    def open(self, text=b'', secure=False):
        """A connection that has sent TEXT, over TLS (HTTP/1.1) when SECURE."""
        s = socket.create_connection((self.address, self.https if secure else self.http), 10)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if secure:
            s = self.tls.wrap_socket(s, server_hostname='vtr.local')
        if text:
            s.sendall(text)
        return s


def read_all(s, timeout):
    """Everything S sends before it closes; raises when that takes over TIMEOUT."""
    s.settimeout(timeout)
    text = b''
    while True:
        part = s.recv(65536)
        if not part:
            return text
        text += part


def unanswered(s, timeout, what):
    """Raises unless S is closed within TIMEOUT seconds with nothing sent: by a FIN, or by
    a reset, as Linux closes a socket whose request was never read (RFC 9293 3.10.4)."""
    try:
        text = read_all(s, timeout)
    except ConnectionResetError:
        return
    if text != b'':
        raise RuntimeError('%s was answered: %r' % (what, text[:200]))


def silent(s, seconds, what):
    """Raises unless S neither sends nor closes for SECONDS."""
    s.settimeout(seconds)
    try:
        got = s.recv(1)
    except TimeoutError:
        return
    raise RuntimeError('%s did not wait: %r' % (what, got))


def greeted(s, what):
    text = read_all(s, 10)
    if not text.startswith(b'HTTP/1.1 200 ') or not text.endswith(b'\r\n\r\n' + GREETING):
        raise RuntimeError('%s: %r' % (what, text[:200]))


def counters(host):
    """/metrics' `http` object."""
    text = read_all(host.open(GET.replace(b'/ ', b'/metrics ', 1) % CLOSE), 10)
    head, _, body = text.partition(b'\r\n\r\n')
    if not head.startswith(b'HTTP/1.1 200 '):
        raise RuntimeError('/metrics: %r' % text[:200])
    return json.loads(body)['http']


def settled(host):
    """The counters once no connection but the asking one is left."""
    deadline = time.monotonic() + 10
    while True:
        now = counters(host)
        if now['active'] == 1:
            return now
        if time.monotonic() > deadline:
            raise RuntimeError('connections left over: %r' % now)
        time.sleep(0.1)


def check_versions(host):
    """The greeting over HTTP, HTTPS with HTTP/1.1, and HTTP/2 (curl)."""
    greeted(host.open(GET % CLOSE), 'HTTP')
    if not host.ca:
        return
    greeted(host.open(GET % CLOSE, secure=True), 'HTTPS')
    run = subprocess.run(
        ['curl', '-sS', '--http2', '--cacert', host.ca, '--max-time', '10', '--resolve',
         'vtr.local:%d:%s' % (host.https, host.address), '-w', '%{http_version}',
         'https://vtr.local:%d/' % host.https], capture_output=True, check=False)
    if run.stdout != GREETING + b'2':
        raise RuntimeError('HTTP/2: %r %r' % (run.stdout, run.stderr))


def check_recovery(host, kind):
    """With every buffer of KIND's pool held, a plain and a TLS connection wait, then both
    are served once one buffer is given back; the other holders are left alone."""
    before = settled(host)
    if kind == 'request':
        held = [host.open() for _ in range(REQUESTS)]
    else:
        held = [host.open(POST) for _ in range(RESPONSES)]
    time.sleep(0.5)  # their buffers taken
    waiting = [host.open(GET % CLOSE, secure=bool(host.ca)), host.open(GET % CLOSE)]
    for s in waiting:
        silent(s, 1, 'a connection with no %s buffer' % kind)
    if kind == 'request':
        held[0].close()
    else:
        held[0].sendall(NOTE)
        if not read_all(held[0], 10).endswith(b'noted\n'):
            raise RuntimeError('the finished upload was not answered')
    for s in waiting:
        greeted(s, 'after a %s buffer came back' % kind)
    silent(held[1], 0.2, 'a holder')
    for s in held:
        s.close()
    after = settled(host)
    for name in ('timeouts', 'no_buffer'):
        if after[name] != before[name]:
            raise RuntimeError('%s went from %d to %d while a %s buffer was waited for' %
                               (name, before[name], after[name], kind))
    print('waits: no %s buffer: %s waited, then were served' %
          (kind, 'an HTTPS and an HTTP connection' if host.ca else 'two HTTP connections'))


def expired(started, what):
    took = time.monotonic() - started
    if not TIMEOUT - EARLY <= took <= TIMEOUT + LATE:
        raise RuntimeError('%s ended after %.1f s, wanted %d' % (what, took, TIMEOUT))
    return took


def check_expiry(host):
    """A wait for a request buffer that runs out closes without a response and counts in
    `timeouts`, not `no_buffer`; an upload stalled meanwhile gets its 408."""
    before = settled(host)
    held = [host.open() for _ in range(REQUESTS)]
    time.sleep(0.5)
    opened = time.monotonic()
    waiting = host.open(GET % CLOSE)
    time.sleep(5)
    posted = time.monotonic()
    held[0].sendall(POST)  # its 408 comes after the wait has run out
    time.sleep(10)
    for s in held[1:]:     # one more request each, so they outlast the wait too
        s.sendall(GET % b'')
        s.settimeout(10)
        if not s.recv(4096).startswith(b'HTTP/1.1 200 '):
            raise RuntimeError('a holder was not served')
    unanswered(waiting, TIMEOUT, 'an expired wait')
    took = expired(opened, 'the wait')
    text = read_all(held[0], TIMEOUT)
    if not text.startswith(b'HTTP/1.1 408 '):
        raise RuntimeError('the stalled upload: %r' % text[:200])
    stalled = expired(posted, 'the stalled upload')
    for s in held:
        s.close()
    after = settled(host)
    if after['timeouts'] != before['timeouts'] + 2 or after['no_buffer'] != before['no_buffer']:
        raise RuntimeError('counters: %r, then %r' % (before, after))
    print('waits: a wait closed unanswered at %.1f s; a stalled upload 408 at %.1f s' %
          (took, stalled))


def exercise(host):
    """Every check; the expiry, half a minute, on the program with HTTPS alone."""
    check_versions(host)
    check_recovery(host, 'response')
    check_recovery(host, 'request')
    if host.ca:
        check_expiry(host)
