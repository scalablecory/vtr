#!/usr/bin/env python3
"""hello_web_events (tests/events_app.cpp) as a Linux process on the Linux web host (ctest
hello_web_events_linux), in an unprivileged network namespace with its own mounts: a
program that passes web::https and web::event_log but not web::ntp, so the host's realtime
clock is its Date source. dnsmasq on the loopback addresses names upstream.test with an A
record (127.0.0.1) and an AAAA record (::1), and /etc/resolv.conf (bind-mounted) names it
at ::1, then at 127.0.0.1; an HTTP server here plays upstream.test on port 80.

1. the process prints its serving lines on --port 8080 and --https-port 8443;
2. GET / is the greeting over HTTP and over HTTPS (TLS 1.3, the chain verified to the root
   in CA for vtr.local), each with a Date field within a minute of the system's time;
3. web::connection_limit{LIMIT} reaches the HTTPS server's budget: with the plain port's
   share held (the limit less the HTTPS port's reserve), the next plain GET is 503 and
   an HTTPS GET is still 200;
4. GET /fetch (the host's fetcher, by name) is 200 with upstream.test's Date: without
   web::ipv6 over IPv4 though upstream.test listens on both families and has an AAAA
   record, which is not asked (dnsmasq's query log), the IPv4 name server alone asked;
5. SIGTERM: the process exits 0, and stderr (the event log) has a line for each request,
   the TLS handshake and the fetch's lookup.

With --ipv6 (hello_web_events6: HELLO_EVENTS_IPV6, web::ipv6), step 4 instead: the fetch
asks AAAA and connects to ::1, resolving through ::1, resolv.conf's first server (decision
0108 item 33); then, with upstream.test listening on 127.0.0.1 alone, ::1 refuses and the
fetch connects to the A record's address.

usage: events_linux_test.py BINARY CA [--ipv6]
"""
import http.client
import http.server
import os
import re
import signal
import socket
import ssl
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import log_lines  # noqa: E402
import netns  # noqa: E402
import run_dir  # noqa: E402
from hello_linux_test import date_problem, get  # noqa: E402

LIMIT = 8  # events_app.cpp's web::connection_limit: change both
# The event log's lines on stderr (plain: a pipe), as hello_linux_test.py's PLAIN_LINES.
LOG_LINES = [
    r'^\+\d+\.\d{3} I http 127\.0\.0\.1 GET / HTTP/1\.1 200 ',
    r'^\+\d+\.\d{3} I tls  handshake, ALPN \(none\) ' + log_lines.ELAPSED + '$',
    r'^\+\d+\.\d{3} I http 127\.0\.0\.1 GET /fetch HTTP/1\.1 200 ',
    # The fetch, an operation under the request whose handler gave its web::cause.
    r'^\+\d+\.\d{3} I http > #\d+ GET upstream\.test/ \(in #\d+\)$',
]
# The fetch's lookup: the A record's address, or with --ipv6 the AAAA record's.
LOOKUP_LINE = r'^\+\d+\.\d{3} I dns  (?:AAAA|A) upstream\.test → %s ' + log_lines.ELAPSED + '$'


class Upstream:
    """upstream.test: an HTTP server on port 80, of both families (a dual-stack socket on
    the unspecified address) or on the address ADDRESS alone (IPv4, or IPv6 with IPv4
    refused), recording each client's address."""

    def __init__(self, dual, address='127.0.0.1'):
        peers = self.peers = []
        dates = self.dates = []

        class Handler(http.server.BaseHTTPRequestHandler):
            def date_time_string(self, timestamp=None):
                value = super().date_time_string(timestamp)
                dates.append(value)
                return value

            def do_GET(self):  # noqa: N802 (http.server's name)
                peers.append(self.client_address[0])
                body = b'upstream\n'
                self.send_response(200)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        six = dual or ':' in address

        class Server(http.server.HTTPServer):
            address_family = socket.AF_INET6 if six else socket.AF_INET

            def server_bind(self):
                if six:
                    self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY,
                                           0 if dual else 1)
                super().server_bind()

        self.server = Server(('::' if dual else address, 80), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def stop(self):
        self.server.shutdown()
        self.server.server_close()


def own_resolver(tmp):
    """dnsmasq on ::1 and 127.0.0.1 naming upstream.test (A and AAAA), logging each query,
    and /etc/resolv.conf naming it at ::1 first: (process, log path)."""
    conf = os.path.join(tmp, 'resolv.conf')
    with open(conf, 'w') as f:
        f.write('nameserver ::1\nnameserver 127.0.0.1\n')
    netns.sh('mount', '--bind', conf, '/etc/resolv.conf')
    env = dict(os.environ, LD_PRELOAD=netns._shim(tmp))  # pylint: disable=protected-access
    log = os.path.join(tmp, 'dnsmasq.log')
    proc = subprocess.Popen(
        ['dnsmasq', '--user=root', '--group=root', '--port=53', '--conf-file=/dev/null',
         '--interface=lo', '--bind-interfaces', '--keep-in-foreground', '--no-resolv',
         '--no-hosts', '--address=/upstream.test/127.0.0.1', '--address=/upstream.test/::1',
         '--log-queries', '--log-facility=' + log,
         '--pid-file=' + os.path.join(tmp, 'pid')], env=env)
    time.sleep(0.3)
    if proc.poll() is not None:
        raise RuntimeError('dnsmasq failed to start: ' + open(log).read())
    return proc, log


def admitted_connection(port=8080, timeout=3):
    """Observe admission on /, retaining its slot for the single fetch.

    Closing the limit probes only queues peer EOFs. run_plain releases their budget
    after its HTTP coroutine completes; another accept can precede those completions.
    Only an empty 503 is transient here. Keep the admitted transport: closing a
    successful probe and reconnecting would introduce the same race again.
    """
    deadline = time.monotonic() + timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RuntimeError('plain admission did not recover before deadline')
        conn = http.client.HTTPConnection('127.0.0.1', port, timeout=remaining)
        try:
            conn.request('GET', '/', headers={'Host': 'vtr.local'})
            response = conn.getresponse()
            body = response.read()
            if response.status == 200 and body == b'Hello from vtr!\n' and conn.sock:
                conn.auto_open = 0  # a reconnect would lose the observed admission
                return conn
            if response.status != 503 or body != b'':
                raise RuntimeError('admission probe: %r' % ((response.status, body),))
        except BaseException:
            conn.close()
            raise
        conn.close()
        # Poll only the observed busy state, under one deadline (including I/O).
        time.sleep(min(0.01, max(0, deadline - time.monotonic())))


def check_fetch(upstream, peer):
    """GET /fetch: 200 with a Date, upstream.test having seen one request from `peer`."""
    before = len(upstream.peers)
    conn = admitted_connection()
    transport = conn.sock
    try:
        transport.settimeout(10)  # fetch has its own I/O budget, as hello_linux_test.get
        conn.request('GET', '/fetch', headers={'Host': 'vtr.local'})
        if conn.sock is not transport:
            raise RuntimeError('fetch reconnected after admission')
        response = conn.getresponse()
        status, body = response.status, response.read().decode('utf-8', 'replace')
    finally:
        conn.close()
    if status != 200 or date_problem(body):
        raise RuntimeError('GET /fetch: %r, wanted 200 and upstream.test\'s Date' %
                           ((status, body),))
    if upstream.peers[before:] != [peer]:
        raise RuntimeError('upstream.test saw %r, wanted one request from %s' %
                           (upstream.peers[before:], peer))
    print('events_linux: GET /fetch 200, connected from %s' % peer)


def check_fetches(ipv6, dns_log):
    """Step 4 (the docstring): the fetch's family and the queries it asked."""
    upstream = Upstream(dual=True)
    try:
        check_fetch(upstream, '::1' if ipv6 else '::ffff:127.0.0.1')
    finally:
        upstream.stop()
    asked = open(dns_log).read()
    aaaa = re.search(r'query\[AAAA\] upstream\.test from (\S+)', asked)
    a = re.search(r'query\[A\] upstream\.test from (\S+)', asked)
    if ipv6 and (aaaa is None or aaaa.group(1) != '::1'):
        raise RuntimeError('no AAAA query for upstream.test from ::1 in %r' % asked[-600:])
    if not ipv6 and (aaaa is not None or a is None or a.group(1) != '127.0.0.1'):
        raise RuntimeError('wanted an A query from 127.0.0.1 alone, no AAAA: %r' % asked[-600:])
    if ipv6:
        upstream = Upstream(dual=False)
        try:
            check_fetch(upstream, '127.0.0.1')
        finally:
            upstream.stop()


def check_limit(tls):
    """Step 3 (the docstring): with LIMIT connections over both ports and a quarter kept
    for each (web_host::reserve_for), the plain port holds LIMIT - LIMIT // 4 and answers
    the next 503, while HTTPS still serves."""
    plain = LIMIT - LIMIT // 4
    held = [socket.create_connection(('127.0.0.1', 8080), timeout=5) for _ in range(plain)]
    try:
        status, body, _ = get(8080, '/')
        if status != 503:
            raise RuntimeError('with %d plain connections held: %r, wanted 503' %
                               (plain, (status, body)))
        status, body, _ = get(8443, '/', tls)
        if status != 200:
            raise RuntimeError('HTTPS with %d plain connections held: %r, wanted 200' %
                               (plain, (status, body)))
    finally:
        for s in held:
            s.close()
    print('events_linux: %d plain connections held, the next answered 503, HTTPS served' %
          plain)


def main():
    binary, ca = sys.argv[1], sys.argv[2]
    ipv6 = '--ipv6' in sys.argv
    tls = ssl.create_default_context(cafile=ca)
    tls.minimum_version = ssl.TLSVersion.TLSv1_3
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    tmp = run_dir.make('events-linux')
    dns, dns_log = own_resolver(tmp)
    proc = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443'],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    problem = None
    try:
        wanted = ['serving on http://127.0.0.1:8080/']
        wanted += ['serving on http://[::1]:8080/'] if ipv6 else []
        wanted += ['serving on https://127.0.0.1:8443/']
        wanted += ['serving on https://[::1]:8443/'] if ipv6 else []
        seen = [proc.stdout.readline().strip() for _ in wanted]
        if seen != wanted:
            raise RuntimeError('output %r, wanted %r' % (seen, wanted))
        for port, scheme in ((8080, None), (8443, tls)):
            name = 'https' if scheme else 'http'
            status, body, date = get(port, '/', scheme)
            if status != 200 or body != 'Hello from vtr!\n':
                raise RuntimeError('GET / (%s): %r' % (name, (status, body)))
            dated = date_problem(date)
            if dated:
                raise RuntimeError('GET / (%s): %s' % (name, dated))
            print('events_linux: GET / 200 (%s), Date %s' % (name, date))
        check_limit(tls)
        check_fetches(ipv6, dns_log)
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=10)
        if code != 0:
            raise RuntimeError('exit status %d after SIGTERM, wanted 0' % code)
        logged = proc.stderr.read()
        # Each line as it was and undecorated (log_lines.py): the fetch's start is matched
        # with its number and parent, the rest as the lines they were before operations.
        lines = logged.splitlines() + log_lines.undecorated(logged).splitlines()
        for want in LOG_LINES + [LOOKUP_LINE % re.escape('::1' if ipv6 else '127.0.0.1')]:
            if not any(re.match(want, line) for line in lines):
                raise RuntimeError('no log line matching %r in %r' % (want, lines[-20:]))
        print('events_linux: the event log has the requests, the handshake and the lookup')
    except (RuntimeError, subprocess.TimeoutExpired, OSError) as e:
        problem = str(e)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        dns.terminate()
        dns.wait()
    if problem:
        sys.exit('events_linux FAILED: ' + problem)
    print('events_linux ok')


if __name__ == '__main__':
    main()
