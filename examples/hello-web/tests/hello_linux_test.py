#!/usr/bin/env python3
"""hello-web as a Linux process on the Linux web host (ctest hello_web_linux), in an
unprivileged network namespace with its own mounts, so its
ports and its /etc/resolv.conf are its own. The namespace has a real NTP peer (chronyd
serving its local clock on 127.0.0.1, ntp_peer.py) and dnsmasq on 127.0.0.1 naming it
pool.ntp.org, which /etc/resolv.conf (bind-mounted) points at:

0. --arena-page refuses a page size out of range (exit 2), and the runs below take pages of 8192
   bytes; --h3-connections refuses a count outside 1 to 1000000 (exit 2); the host raises
   RLIMIT_NOFILE's soft limit to the hard one, and exits 2 when the limit cannot hold its connection
   limit (EMFILE never reaches accept);
1. the process prints its serving line(s) on --port 8080 (and --https-port 8443);
2. GET /now is 503 with Retry-After (or already the time) until web::ntp's clock is set,
   then 200 with the time (JSON, "synchronized") within 2 s of the system's; GET /ntp
   shows the step and the source, as text and, asked for JSON, as JSON with Vary: Accept;
3. GET / is the greeting, GET /items/1 an item, GET /items/9 404, over HTTP, each with a
   Date field (an IMF-fixdate within a minute of now: the NTP clock);
4. with --https: the certificate the host made (web::https{}, self-signed) is the one whose
   fingerprint and key pin it printed, and names 127.0.0.1; the same three, Date included,
   over HTTPS on 8443 (TLS 1.3, verified against that certificate alone), from the same
   table, and through curl pinning the key over HTTP/1.1 and HTTP/2 (self_signed_check.py);
   /cert serves the fingerprint and pin; curl POSTs an item as JSON over each (201, read
   back over HTTP), a bad one (400, its problem) and a text body (415);
4b. with --h3 too: the serving lines name h3 on 8443; aioquic (h3_fetch.py, h3_client.py)
   fetches /, /items/1, /items/9, /metrics and the dashboard over HTTP/3 on UDP 8443 on one
   connection, pinning the key, from each host address; port 8080 announces
   `h3=":8443"; ma=86400, h2=":8443"; ma=86400` by Alt-Svc and TCP 8443 `h3=":8443";
   ma=86400` (decision 0108 item 17); and a client follows Alt-Svc from curl's HTTP/2
   answer to HTTP/3 for the same body; curl with HTTP/3 (decision 0222; exit 77 without
   it) GETs the same three over HTTP/3 alone from each host address on one connection,
   pinning the key, and follows Alt-Svc from TCP to HTTP/3 itself;
5. GET /fail and /fail/plain are 500: with --error-page (hello.cpp passes web::error_page)
   the page (the exception and the trace of its throw, each frame named and classed by the
   executable's appended name table), else a bare 500; with --async-frames (a build with
   VTR_ASYNC_FRAMES) /fail's coroutine is shown waiting at its await of ship, with that line;
   then GET / is still served;
6. SIGTERM: the process exits 0; with --https, after a curl load over HTTP/2 (eight
   multiplexed GETs on one connection, then three POSTs with a body on another; curl
   counts one connection opened per run), its exit lines say it served one HTTP/2
   connection per curl run over HTTP/2 and per ALTSVC probe (h2_altsvc.py; both
   counted in self_signed_check.h2_runs), and one held at
   most its input, output and one request body's buffers from the host's connection
   pool, and at least the three a POST needs.

With --event-log (hello_web: it passes web::event_log), the event log on stderr too:
7. stderr a pipe: a plain line per request, its level by its status (I for 200, N for 404,
   E for /fail's throw), the pool's lookup, the source it added and the clock's step, and
   no ANSI escape anywhere; the lines after the step show UTC, the system's time to 5 s;
   with --https, the HTTP/2 load's lines are two handshakes choosing h2 (one connection
   per curl run) and its eleven requests;
8. stderr a terminal (a pty), in a second run with GET / alone: the same line coloured (the
   level letter in its SGR colour, then SGR 0);
9. a terminal with NO_COLOR=1, in a third: plain again (no-color.org);
10. stderr a pipe of one page nobody reads, in a fourth: 300 requests all answered, and
    once the pipe is read the next line follows a notice of the lines dropped;
11. stderr a pipe whose reader closed, in a fifth: requests answered, SIGTERM exits 0 (the
    host ignores SIGPIPE).

With --https, last: a client of HTTP/2 that takes no body (deaf_h2.py) holds the end after
SIGTERM for LAST_ANSWERS, and not for the server's write_timeout.

With --ipv6 (hello_web: it passes web::ipv6), each port also serves ::1: the serving lines
name [::1], and step 3's requests (and with --https, over HTTPS, the certificate verified
for ::1) are made over IPv6 as well, to the same listener that serves 127.0.0.1.

--sanitized: the build's pages come from the sanitizers' ::operator new, so /metrics' memory
object has no page heap gauge (otherwise it must have one).

--keep: no checks; the host stays up in its namespace, with its NTP peer and resolver and its
log on this terminal, until Ctrl-C. It prints the command that runs something in there and,
for a check to run again and again, the ones for curl and h3_client.py with the host's pin.

usage: hello_linux_test.py BINARY [--https [--h3]] [--error-page] [--event-log] [--ipv6]
                           [--sanitized] [--keep]
"""
import datetime
import email.utils
import fcntl
import http.client
import json
import os
import re
import resource
import signal
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
SANITIZED = '--sanitized' in sys.argv  # no page heap gauge (the docstring)
ASYNC_FRAMES = '--async-frames' in sys.argv  # where /fail waits (the docstring)
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import deaf_h2  # noqa: E402
import listener_options  # noqa: E402
import log_lines  # noqa: E402
import netns  # noqa: E402
import run_dir  # noqa: E402
import tcp_control  # noqa: E402
import ntp_peer  # noqa: E402
import self_signed_check  # noqa: E402
import h3_fetch  # noqa: E402

CHECKS = [('/', 200, 'Hello from vtr!\n'), ('/items/1', 200, '{"id":1,"name":"serve"}'),
          ('/items/9', 404, None)]
LAST_ANSWERS = 5.0  # seconds; web/app.hpp's, at the end of its run
# The checks this run could not make (a peer not installed): exit 77 at the end, never a pass.
skipped = []


# The most connection buffers one HTTP/2 connection may hold under h2_load (one body at a
# time): its input and output, and a pulled body's http2::server::body_buffers (4) plus
# the one its reader may still hold (hello.cpp's router pulls bodies): change both.
H2_BUFFERS_PER_CONNECTION = 2 + 4 + 1


def check_h2_connections(output, wanted):
    """Why the host's exit line on the HTTP/2 connections it served is missing or not
    WANTED (curl's HTTP/2 runs and the ALTSVC probes, each one connection), or None."""
    found = re.search(r'^h2 connections: (\d+)$', output, re.M)
    if not found:
        return 'no "h2 connections" line at exit in %r' % output[-500:]
    if int(found.group(1)) != wanted:
        return 'the host served %s HTTP/2 connections, wanted %d (one per HTTP/2 run)' % (
            found.group(1), wanted)
    print('hello_linux: the host served %d HTTP/2 connections, one per HTTP/2 run' % wanted)
    return None


def check_h2_buffers(output):
    """Why the host's exit line on HTTP/2's connection buffers is missing or out of bounds
    after the curl load (one connection at a time: its input and output, a body while one
    arrives), or None."""
    found = re.search(r'^h2 buffers: at most (\d+) per connection, (\d+) leased from the pool$',
                      output, re.M)
    if not found:
        return 'no "h2 buffers" line at exit in %r' % output[-500:]
    peak, pool_peak = (int(found.group(i)) for i in (1, 2))
    print('hello_linux: an HTTP/2 connection held at most %d connection buffers (the pool '
          'leased %d at most)' % (peak, pool_peak))
    if not 3 <= peak <= H2_BUFFERS_PER_CONNECTION:
        return 'HTTP/2 held %d buffers, wanted 3 (a POST\'s body) to %d' % (
            peak, H2_BUFFERS_PER_CONNECTION)
    # curl runs one connection at a time, so the pool leased what one connection held at most.
    if not peak <= pool_peak <= H2_BUFFERS_PER_CONNECTION:
        return 'the pool leased %d at most, outside %d (one connection\'s) to %d' % (
            pool_peak, peak, H2_BUFFERS_PER_CONNECTION)
    return None


def check_h3(hosts, pem, pin, tls):
    """Why HTTP/3 (step 4b) is not served as it should be, or None."""
    announced = (get(8080, '/', field='Alt-Svc')[2],
                 get(8443, '/', tls, field='Alt-Svc', name='127.0.0.1')[2])
    return h3_fetch.check_host(hosts, 8443, CHECKS, pem, pin, announced,
                               lambda s: print('hello_linux: ' + s))


def date_problem(value):
    """Why a Date field value is not an IMF-fixdate within a minute of now (RFC 9110
    5.6.7, 6.6.1), or None."""
    if value is None:
        return 'no Date field'
    try:
        sent = email.utils.parsedate_to_datetime(value)
    except (TypeError, ValueError):
        return 'Date %r does not parse' % value
    if not value.endswith(' GMT') or len(value) != 29:
        return 'Date %r is not an IMF-fixdate' % value
    skew = abs((sent - datetime.datetime.now(datetime.timezone.utc)).total_seconds())
    if skew > 60:
        return 'Date %r is %d s from now' % (value, skew)
    return None


def get(port, path, tls=None, field='Date', name='vtr.local', host='127.0.0.1', accept=None):
    """(status, body, `field`) of GET path on `host`, over HTTPS when `tls` is an ssl
    context (the certificate verified for `name`: the self-signed one names 127.0.0.1, and
    ::1 with web::ipv6; the test credentials vtr.local), with Accept: `accept` if given, or
    (None, error, None)."""
    headers = {'Host': 'vtr.local'}
    if accept is not None:
        headers['Accept'] = accept
    if tls is None:
        c = http.client.HTTPConnection(host, port, timeout=10)
    else:
        c = http.client.HTTPSConnection(host, port, timeout=10, context=tls)
    stage = 'connect'
    connection = None
    try:
        if tls is not None:
            raw = socket.create_connection((host, port), timeout=10)
            connection = tcp_control.tuple_of(raw)
            stage = 'TLS handshake'
            c.sock = tls.wrap_socket(raw, server_hostname=name)
        stage = 'request write'
        c.request('GET', path, headers=headers)
        stage = 'response head'
        r = c.getresponse()
        stage = 'response body'
        return r.status, r.read().decode('utf-8', 'replace'), r.getheader(field)
    except (OSError, http.client.HTTPException) as e:
        return None, '%s: %s%s' % (stage, e, ' [%s]' % connection if connection else ''), None
    finally:
        c.close()


# What hello_web's error page holds for each failing route: the exception, and its trace
# named and classed by the name table appended to the executable (vtr_app's TRACES; decision
# 0107 item 10), as hello_qemu_test.py's page_named checks the image's (change both). /fail
# is a coroutine that awaits ship, a coroutine whose call to take() raises a vtr::failure,
# which fail wraps in its own order_failed (std::throw_with_nested, decision 0107 item 8).
# The page's layout shades the application's calls, each with its place and source line. Its
# text shows order_failed first, its awaited frames fail's (the application's), then the
# router's through to the detached task that runs the connection (the platform's); then the
# raise, the root cause: vtr::raise's frame first (the platform's), the application's take()
# and ship() starred; after the machine frames, the coroutine it left first, ship's, then
# one line for those the trace above holds too. /fail/plain throws the application's own
# exception from a plain function, fail_plain(), the first frame and the application's. With
# --async-frames fail's coroutine, awaiting ship, waits at that await, whose line it shows
# (FAIL_WAITS), in the layout and after ship's in the text.
SHADED = (r'<div class="app"><b>%s\(\.\.\.\)</b> at <b>hello\.cpp:\d+</b>'
          r'<code>%s</code></div>\n')
CALLED = r'^  #%s \* 0x[0-9a-f]+ %s at hello\.cpp:\d+\n       %s$'
AWAITED = r'^  #\d+ \* 0x[0-9a-f]+ %s\(\.\.\.\), which begins at hello\.cpp:\d+ \(awaited\)\n'
RAISED = r'vtr::raise&lt;vtr::state_conflict&gt;\(vtr::errc::out_of_range\);'
if ASYNC_FRAMES:
    FAIL_WAITS = (r'<div class="app"><b>fail\(\.\.\.\)</b>, waiting at <b>hello\.cpp:\d+</b>'
                  r'<code>co_await ship\(db\);</code></div>\n')
    FAIL_WAITS_TEXT = (r'  #\d+ \* 0x[0-9a-f]+ fail\(\.\.\.\), waiting at hello\.cpp:\d+ '
                       r'\(awaited\)\n       co_await ship\(db\);\n')
else:
    FAIL_WAITS = r'<div class="app"><b>fail\(\.\.\.\)</b>, which begins at '
    FAIL_WAITS_TEXT = ''
FAIL_PAGES = [
    ('/fail', ('<title>500 Internal Server Error</title>',
               '<h1>the order could not ship</h1>\n<p><b>order_failed</b> <i>thrown from</i> '
               '<b>fail(...)</b> at <b>hello.cpp:',
               'exception: order_failed\nwhat: the order could not ship\n',
               'thrown while handling this, the root cause:\nexception: vtr::state_conflict\n'
               'what: out of range\ncode: out of range\nthrown from: take(...) at hello.cpp:',
               re.compile(SHADED % ('take', RAISED) + SHADED % ('ship', r'take\(db, 9\);') +
                          r'<p class="by">awaited by</p>\n' + FAIL_WAITS),
               re.compile(r'^  #0 0x[0-9a-f]+ vtr::raise&lt;\.\.\.&gt;'
                          r'\(\.\.\.\)\+0x[0-9a-f]+$', re.M),
               re.compile(CALLED % ('1', r'take\(\.\.\.\)', RAISED), re.M),
               re.compile(CALLED % ('2', r'ship\(\.\.\.\)', r'take\(db, 9\);'), re.M),
               re.compile(AWAITED % 'fail' +
                          r'  #\d+ 0x[0-9a-f]+ vtr::web::router&lt;\.\.\.&gt;::pull_body'
                          r'&lt;\.\.\.&gt;\(\.\.\.\) \(awaited\)\n'
                          r'(?:  #\d+ 0x[0-9a-f]+ \S.* \(awaited\)\n)*'
                          r'  #\d+ 0x[0-9a-f]+ vtr::detail::run_detached\(\.\.\.\) \(awaited\)\n'
                          r'\nthrown while handling this, the root cause:\n', re.M),
               re.compile(AWAITED % 'ship' + FAIL_WAITS_TEXT +
                          r'  \(from here the same [1-9]\d* coroutines as above\)$', re.M))),
    ('/fail/plain', ('<title>500 Internal Server Error</title>', 'exception: oops',
                     "calls, the latest first (*: the application's own code):\n  #0 * 0x",
                     re.compile(CALLED % ('0', r'fail_plain\(\)', r'throw oops\{\};'), re.M))),
]


def check_fail(error_page):
    """GET /fail and /fail/plain on 8080, each then GET / on a new connection: why it is
    wrong, or None. With `error_page` (hello.cpp passes web::error_page) each 500 is the
    page (FAIL_PAGES); without it a bare 500."""
    for path, parts in FAIL_PAGES:
        status, body, _ = get(8080, path)
        if status != 500:
            return 'GET %s: %r, wanted 500' % (path, status)
        if error_page:
            for part in parts:
                if isinstance(part, re.Pattern):
                    if not part.search(body):
                        return 'GET %s: the page lacks %r:\n%s' % (path, part.pattern, body)
                    continue
                if part not in body:
                    return 'GET %s: the page lacks %r:\n%s' % (path, part, body)
        elif body:
            return 'GET %s: a body %r without the error page' % (path, body[:200])
        print('hello_linux: GET %s 500 (%s)' % (path, 'the page' if error_page else 'bare'))
        if get(8080, '/')[0] != 200:
            return 'GET / after %s: not 200' % path
    return None


def check_time():
    """GET /now until web::ntp's clock is set (503 with Retry-After until then), then the
    time, and /ntp: why it is wrong, or None."""
    deadline = time.monotonic() + 30
    while True:
        status, body, retry = get(8080, '/now', field='Retry-After')
        if status == 200:
            break
        if status != 503 or retry is None or int(retry) < 1:
            return 'GET /now: %r (Retry-After %r), wanted 503 with Retry-After' % (
                (status, body), retry)
        if time.monotonic() > deadline:
            return 'GET /now: still 503 after 30 s'
        time.sleep(0.5)
    # The Linux host has no RTC seed: NTP's first step is the whole distance from the raw
    # clock's epoch, but the offset is what it left (decision 0108 amendment A5), within the
    # default slack as on every host.
    late = ntp_peer.time_problem(body)
    if late:
        return late
    # /now answered, so the clock is set: the page says synchronized as /now does (the
    # clock's state, whether or not the discipline has had its first update), with the
    # step, the source and a stratum one more than chronyd's local clock's.
    status, page, _ = get(8080, '/ntp')
    if (status != 200 or 'steps 1' not in page or '\n127.0.0.1:123 ' not in page or
            not re.search(r'^synchronized yes  stratum ([2-9]|1[0-5])  ', page, re.M)):
        return 'GET /ntp: %r' % ((status, page),)
    # Asked for JSON, the same status as a document (vtr/web/time_json.hpp), varying by Accept:
    # the clock's reading synchronized, and the system synchronized as the text page says it,
    # the clock's view (the discipline's first update may not have come yet), and the step.
    status, doc, vary = get(8080, '/ntp', field='Vary', accept='application/json')
    try:
        report = json.loads(doc)
    except ValueError:
        report = None
    if (status != 200 or vary != 'Accept' or not isinstance(report, dict) or
            report.get('name') != 'pool.ntp.org' or
            report.get('time', {}).get('quality') != 'synchronized' or
            report.get('system', {}).get('synchronized') is not True or
            report['system'].get('steps') != 1 or
            [s.get('server') for s in report.get('sources', [])] != ['127.0.0.1:123']):
        return 'GET /ntp as JSON: %r' % ((status, vary, doc),)
    # /metrics (decision 0116 amendment A1): the server's, the router's, the TLS part's and HTTP/3's
    # counters and the mDNS responder's; the kernel owns TCP/IP and DHCP, so no ip, tcp or dhcp
    # object.
    status, doc, _ = get(8080, '/metrics', accept='application/json')
    try:
        counters = json.loads(doc)
    except ValueError:
        counters = None
    if (status != 200 or not isinstance(counters, dict) or
            not counters.get('uptime_s', 0) > 0 or
            counters.get('http', {}).get('requests', 0) < 3 or
            'not_found' not in counters.get('routes', {}) or
            not counters.get('requests', {}).get('http1', {}).get('2xx', 0) >= 2 or
            '5xx' not in counters.get('requests', {}).get('http2', {}) or
            # The server's own refusals by version (amendment A5): none in this run.
            counters['requests']['http1'].get('bad_requests') != 0 or
            counters['requests']['http2'].get('bad_requests') != 0 or
            counters['requests'].get('unknown') != {'refused': 0} or
            # HTTP/3's own row and its service's counters (amendment A6).
            counters['requests'].get('http3', {}).get('bad_requests') != 0 or
            counters.get('h3', {}).get('slot_refusals') != 0 or
            'handshakes' not in counters.get('tls', {}) or
            'probes' not in counters.get('mdns', {}) or
            'ip' in counters or 'tcp' in counters or 'dhcp' in counters):
        return 'GET /metrics: %r' % ((status, doc),)
    # The memory gauges (amendment A3): the pools the run lists, the connections' holding
    # buffers after the requests above, and the request arenas, which took pages for them.
    # The page heap's gauge is absent under the sanitizers, whose ::operator new serves the
    # pages.
    memory = counters.get('memory', {})
    pools = {p.get('name'): p for p in memory.get('pools', [])}
    if (not {'conn', 'resp', 'ntp', 'ntp dns', 'mdns', 'mdns netlink'} <= set(pools) or
            pools['conn'].get('buffers', 0) < 1 or
            pools['conn'].get('bytes', 0) < pools['conn']['buffers'] * 16384 or
            memory.get('pools_unlisted') != 0 or
            'chunks' not in memory.get('default_pool', {}) or
            memory.get('arenas', {}).get('page_bytes') != 8192 or
            not memory.get('arenas', {}).get('peak_held', 0) > 0 or
            ('page_heap' in memory) == SANITIZED):
        return 'GET /metrics: memory %r' % (memory,)
    # /stability through the same view (web::stability's hook, set by the run).
    status, record, _ = get(8080, '/stability', accept='application/json')
    if status != 200 or not re.match(r'\{("tau0_s":[0-9.e+-]+,)?"samples":\d+,', record):
        return 'GET /stability: %r' % ((status, record),)
    print('hello_linux: GET /now 200 %s; /ntp shows the step from 127.0.0.1, as text and JSON;'
          ' /metrics %s' % (body.strip(), doc[:80]))
    return None


def own_resolver(tmp):
    """dnsmasq on 127.0.0.1 naming pool.ntp.org 127.0.0.1, and /etc/resolv.conf (in the
    namespace's mounts) pointing at it: the process's."""
    conf = os.path.join(tmp, 'resolv.conf')
    with open(conf, 'w') as f:
        f.write('nameserver 127.0.0.1\n')
    netns.sh('mount', '--bind', conf, '/etc/resolv.conf')
    env = dict(os.environ, LD_PRELOAD=netns._shim(tmp))  # pylint: disable=protected-access
    return subprocess.Popen(
        ['dnsmasq', '--user=root', '--group=root', '--port=53', '--conf-file=/dev/null',
         '--interface=lo', '--bind-interfaces', '--keep-in-foreground', '--no-resolv',
         '--no-hosts', '--address=/pool.ntp.org/127.0.0.1',
         '--pid-file=' + os.path.join(tmp, 'pid')], env=env)


# A line's time: the uptime (+S.mmm) until web::ntp has set the clock, then UTC
# (HH:MM:SS.mmm; log's console format).
WHEN = r'(?:\+\d+\.\d{3}|\d{2}:\d{2}:\d{2}\.\d{3})'
# The event log's request lines (log's console format: the time, level letter, category
# padded to four columns, the message: the peer, here the test on 127.0.0.1, and the
# duration last), as stderr shows them plain.
PLAIN_LINES = [
    r'^' + WHEN + r' I http 127\.0\.0\.1 GET / HTTP/1\.1 200 ' + log_lines.ELAPSED + '$',
    r'^' + WHEN + r' I http 127\.0\.0\.1 GET /items/1 HTTP/1\.1 200 ',
    r'^' + WHEN + r' N http 127\.0\.0\.1 GET /items/9 HTTP/1\.1 404 ',
    r'^' + WHEN + r' E http 127\.0\.0\.1 GET /fail HTTP/1\.1 threw: 500 ',
    r'^' + WHEN + r' I dns  A pool\.ntp\.org → 127\.0\.0\.1 ' + log_lines.ELAPSED + '$',
    r'^' + WHEN + r' I ntp  127\.0\.0\.1 added from the pool$',
    r'^' + WHEN + r' I ntp  clock stepped by -?\d+\.\d{3} (?:us|ms|s)$',
    # hello.cpp passes web::mdns; the namespace has no default route, so the name waits for
    # an interface (platforms/web-host/linux/include/vtr/web_host/host_mdns.hpp's notice:
    # change both).
    r'^mdns: no default route \(--interface IF names one\): vtr\.local waits for an '
    r'interface$',
]
# GET /'s end on a terminal: the letter in the info colour (SGR 37), the category in
# http's (37), the end's mark in done's (92, log::kind_color), each followed by SGR 0; its
# number, its time and the message plain.
COLOURED_LINE = re.compile(
    WHEN + r' \x1b\[37mI\x1b\[0m \x1b\[37mhttp\x1b\[0m \x1b\[92m<\x1b\[0m #\d+ \(' +
    log_lines.ELAPSED + r'\) 127\.0\.0\.1 GET / HTTP/1\.1 200\r?\n')


def utc_problem(text, done_at):
    """Why the GET / lines (made after /now answered, so after the clock was set) do not
    show UTC within 5 s before `done_at` (the system's time once they were made; the NTP
    peer serves the system's clock), or None."""
    shown = [line[:12] for line in text.splitlines()
             if re.match(r'^\d{2}:\d{2}:\d{2}\.\d{3} I http 127\.0\.0\.1 GET / HTTP/1\.1 200 ',
                         line)]
    if not shown:
        return 'no GET / line in UTC after the clock was set:\n%s' % text[-2000:]
    now = done_at.hour * 3600 + done_at.minute * 60 + done_at.second + done_at.microsecond / 1e6
    for stamp in shown:
        h, m, s = stamp.split(':')
        behind = (now - (int(h) * 3600 + int(m) * 60 + float(s))) % 86400
        if behind > 5 and behind < 86400 - 1:
            return 'GET / logged at %s UTC, %.3f s before %s' % (stamp, behind, done_at)
    print('hello_linux: after the step, lines show UTC (%s)' % shown[-1])
    return None


def check_plain_log(text, done_at):
    """Why stderr (a pipe) is not the plain event log of the run's requests, or None."""
    if '\x1b' in text:
        return 'an escape in the log on a pipe: %r' % text[:400]
    text = log_lines.undecorated(text)
    lines = text.splitlines()
    for want in PLAIN_LINES:
        if not any(re.match(want, line) for line in lines):
            return 'no log line matching %r in:\n%s' % (want, text[-2000:])
    print('hello_linux: the event log on a pipe is plain, %d lines' % len(lines))
    return utc_problem(text, done_at)


def serve_with_stderr(args, stderr):
    """Starts the program with `stderr`: the process, once it printed its serving line,
    or None."""
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=stderr, text=True)
    if 'serving on' not in proc.stdout.readline():
        proc.kill()
        proc.wait()
        return None
    return proc


def stop_problem(proc):
    """SIGTERM: why the process did not exit 0, or None."""
    proc.send_signal(signal.SIGTERM)
    try:
        code = proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        return 'no exit 10 s after SIGTERM'
    return None if code == 0 else 'exit status %d after SIGTERM, wanted 0' % code


# Requests made while nobody reads stderr, each on a connection of its own: each logs four
# lines (its start and its end, an operation, and its connection's, decision 0244 and its
# amendment A1; the connection's status prints none) of 40 to 60 bytes, so far more than
# the one page the pipe is cut to holds.
STALLED_REQUESTS = 300
STALLED_LINES = 4 * STALLED_REQUESTS


def check_stalled_stderr(args):
    """stderr a pipe of one page that nobody reads: every request is still answered, the
    lines that did not fit are dropped, and once the pipe is read the next line follows a
    notice of how many. Why not, or None."""
    reader, writer = os.pipe()
    fcntl.fcntl(writer, fcntl.F_SETPIPE_SZ, 4096)
    proc = serve_with_stderr(args, writer)
    os.close(writer)
    if proc is None:
        os.close(reader)
        return 'no serving line with stderr a pipe nobody reads'
    try:
        for i in range(STALLED_REQUESTS):
            status = get(8080, '/')[0]
            if status != 200:
                return 'GET / %d with stderr unread: %r, wanted 200' % (i + 1, status)
        os.set_blocking(reader, False)
        # The page the pipe held, kept: the last connection's close comes after its request's
        # end, so the drain may write the notice with it while the page is being read.
        page = b''
        while True:
            try:
                chunk = os.read(reader, 65536)
                if not chunk:
                    break
                page += chunk
            except BlockingIOError:
                break
        if get(8080, '/items/1')[0] != 200:
            return 'GET /items/1 after the reader caught up: not 200'
        time.sleep(0.2)  # the drain writes the lines when the request ends
        after = b''
        try:
            while True:
                chunk = os.read(reader, 65536)
                if not chunk:
                    break
                after += chunk
        except BlockingIOError:
            pass
        text = (page + after).decode('utf-8', 'replace')
        notice = re.search(r'^log: (\d+) lines dropped: the output was not ready$', text, re.M)
        if (not notice or
                not re.search(r'^\S+ I http < #\d+ \([^)]*\) 127\.0\.0\.1 GET /items/1 '
                              r'HTTP/1\.1 200$', text[notice.end():], re.M)):
            return 'no drop notice before the next line: %r' % text[:600]
        dropped = int(notice.group(1))
        # The page held at most 4096 / 40 lines (a GET / line is over 40 bytes): the rest
        # of the run's were dropped.
        if not STALLED_LINES - 4096 // 40 <= dropped <= STALLED_LINES + 50:
            return '%d lines dropped, wanted about %d' % (dropped, STALLED_LINES)
        print('hello_linux: stderr unread: %d requests answered, %d lines dropped and noted'
              % (STALLED_REQUESTS, dropped))
        return stop_problem(proc)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(reader)


def check_gone_stderr(args):
    """stderr a pipe whose reader closed: requests are still answered, and SIGTERM still
    ends the process with 0 (SIGPIPE ignored). Why not, or None."""
    reader, writer = os.pipe()
    proc = serve_with_stderr(args, writer)
    os.close(writer)
    os.close(reader)
    if proc is None:
        return 'no serving line with stderr a pipe'
    try:
        for i in range(5):
            status = get(8080, '/')[0]
            if status != 200:
                return 'GET / %d with stderr\'s reader gone: %r (exit %r)' % (
                    i + 1, status, proc.poll())
        print('hello_linux: stderr\'s reader gone: requests answered')
        return stop_problem(proc)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def check_deaf_h2(args):
    """A client of HTTP/2 that takes no body holds the end after SIGTERM for LAST_ANSWERS, and not
    for the server's write_timeout. Why not, or None."""
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        wait_serving(proc, True, False, False)
        with deaf_h2.connect('127.0.0.1', 8443):
            began = time.monotonic()
            problem = stop_problem(proc)
            took = time.monotonic() - began
        if problem is None and not LAST_ANSWERS - 1 < took < LAST_ANSWERS + 2:
            problem = 'the end took %.1f s' % took
        if problem:
            return 'a client of HTTP/2 that takes no body: ' + problem
        print('hello_linux: a client of HTTP/2 that takes no body holds the end for %.1f s' % took)
        return None
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def terminal_run(args, no_color):
    """Runs the program with stderr a pty, GETs /, stops it: what the pty showed."""
    master, slave = os.openpty()
    env = dict(os.environ)
    env.pop('NO_COLOR', None)
    if no_color:
        env['NO_COLOR'] = '1'
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=slave, env=env, text=True)
    os.close(slave)
    try:
        if 'serving on' not in proc.stdout.readline():
            return None
        get(8080, '/')
        time.sleep(0.2)  # the drain writes the line when the request ends
        proc.send_signal(signal.SIGTERM)
        proc.wait(timeout=10)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    shown = b''
    while True:
        try:
            chunk = os.read(master, 4096)
        except OSError:  # EIO once the pty's other side is closed and read out
            break
        if not chunk:
            break
        shown += chunk
    os.close(master)
    return shown.decode('utf-8', 'replace')


def check_terminal_log(args):
    """Why stderr on a terminal is not coloured, or with NO_COLOR not plain: or None."""
    coloured = terminal_run(args, no_color=False)
    if coloured is None or not COLOURED_LINE.search(coloured):
        return 'no coloured GET / line on a terminal: %r' % (coloured or '')[-600:]
    print('hello_linux: the event log on a terminal is coloured')
    plain = terminal_run(args, no_color=True)
    if (plain is None or '\x1b' in plain or
            not re.search(r' I http < #\d+ \(' + log_lines.ELAPSED +
                          r'\) 127\.0\.0\.1 GET / HTTP/1\.1 200\r?\n', plain)):
        return 'with NO_COLOR, not a plain GET / line: %r' % (plain or '')[-600:]
    print('hello_linux: with NO_COLOR, the event log on a terminal is plain')
    return None


def check_page_option(binary):
    """--arena-page: a size outside 256 to 1048576 bytes, or not a number, exits 2 naming
    the option before anything is served; why not, or None."""
    for bad in ('255', '1048577', '4k'):
        run = subprocess.run([binary, '--port', '8081', '--arena-page', bad],
                             capture_output=True, text=True, timeout=10, check=False)
        if run.returncode != 2 or '--arena-page: not a page size' not in run.stderr:
            return '--arena-page %s: exit %d, stderr %r; wanted 2 and the refusal' % (
                bad, run.returncode, run.stderr[-300:])
    print('hello_linux: --arena-page refuses a size out of range')
    for bad in ('0', '1000001', '00000001', 'x'):
        run = subprocess.run([binary, '--port', '8081', '--h3-connections', bad],
                             capture_output=True, text=True, timeout=10, check=False)
        wanted = '--h3-connections: not a connection count (1 to 1000000): %s\n' % bad
        if run.returncode != 2 or run.stderr != wanted:
            return '--h3-connections %s: exit %d, stderr %r; wanted 2 and %r' % (
                bad, run.returncode, run.stderr[-300:], wanted)
    print('hello_linux: --h3-connections refuses a count out of range')
    return None


def check_descriptor_limit(binary):
    """The host raises RLIMIT_NOFILE's soft limit to its hard limit, and exits 2 when even the
    hard limit leaves no descriptor for a connection; why not, or None."""
    _, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    if hard != resource.RLIM_INFINITY and hard < 1024:
        return 'the hard RLIMIT_NOFILE is %d: too small to show the soft one raised' % hard
    tight = subprocess.run([binary, '--port', '8082'], capture_output=True, text=True,
                           timeout=10, check=False,
                           preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_NOFILE, (40, 40)))
    if tight.returncode != 2 or 'RLIMIT_NOFILE allows 40 descriptors' not in tight.stderr:
        return 'RLIMIT_NOFILE 40: exit %d, stderr %r; wanted 2 and the refusal' % (
            tight.returncode, tight.stderr[-300:])
    proc = subprocess.Popen(
        [binary, '--port', '8082'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        text=True, preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_NOFILE, (40, hard)))
    try:
        line = ''
        for _ in range(20):  # the serving line comes after the certificate's lines
            line = proc.stdout.readline()
            if not line or 'serving on' in line:
                break
        if 'serving on' not in line:
            return 'soft RLIMIT_NOFILE 40 under a hard %d: not serving: %r' % (hard, line)
        with open('/proc/%d/limits' % proc.pid) as f:
            row = [x for x in f if x.startswith('Max open files')][0].split()
        want = 'unlimited' if hard == resource.RLIM_INFINITY else str(hard)
        if row[3] != want:
            return 'soft RLIMIT_NOFILE %s after start, wanted the hard limit %s' % (row[3], want)
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    print('hello_linux: the host raises its descriptor limit and refuses one too small')
    return None


def print_failure_output(proc, event_log):
    """Keep bounded server evidence in CTest's output when an early request fails."""
    sys.stdout.write(proc.stdout.read()[-2000:])
    if event_log:
        sys.stdout.write('\n--- remaining server event log ---\n')
        sys.stdout.write(proc.stderr.read()[-4000:])


def wait_serving(proc, secure, h3, ipv6):
    """Reads the host's stdout until it holds each serving line wanted and, with SECURE, the
    certificate's: what it printed, or a RuntimeError."""
    wanted = ['serving on http://127.0.0.1:8080/']
    if ipv6:
        wanted.append('serving on http://[::1]:8080/')
    if secure:
        wanted.append('serving on https://127.0.0.1:8443/')
        if ipv6:
            wanted.append('serving on https://[::1]:8443/')
        if h3:
            wanted.append('serving on h3://127.0.0.1:8443/')
            if ipv6:
                wanted.append('serving on h3://[::1]:8443/')
    seen = []

    def missing():
        return (any(w not in seen for w in wanted) or
                (secure and self_signed_check.identity('\n'.join(seen)) is None))
    while missing() and len(seen) < 12:
        line = proc.stdout.readline()
        if not line:
            break
        seen.append(line.strip())
    if missing():
        raise RuntimeError('output %r, wanted the lines %r and, with --https, the '
                           'certificate\'s' % (seen, wanted))
    return '\n'.join(seen)


def interrupted(signum, frame):
    raise KeyboardInterrupt


def keep(args, secure, h3, ipv6):
    """--keep: the host ARGS until Ctrl-C or SIGTERM: why it did not serve or stop well, or
    None."""
    signal.signal(signal.SIGTERM, interrupted)
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, text=True)
    try:
        shown = wait_serving(proc, secure, h3, ipv6)
        print(shown)
        # -U first: its root may enter the namespaces it owns.
        enter = 'nsenter -t %d -U -n -m --preserve-credentials ' % os.getpid()
        print('hello_linux: kept until Ctrl-C; run a command beside it with\n  ' + enter +
              'COMMAND\nas in\n  ' + enter + 'curl -si http://127.0.0.1:8080/now')
        if secure:
            pin = self_signed_check.identity(shown)[1]
            print('  %scurl -si --insecure --pinnedpubkey "%s" https://127.0.0.1:8443/' %
                  (enter, pin))
            if h3:
                print('  %s%s %s 127.0.0.1 8443 --pin %s /' % (
                    enter, h3_fetch.python() or 'AIOQUIC_PYTHON',
                    os.path.join(HERE, 'h3_client.py'), pin.removeprefix('sha256//')))
        sys.stdout.flush()
        for line in proc.stdout:  # until the host ends
            print(line, end='', flush=True)
        return 'the host ended with status %d' % proc.wait()
    except RuntimeError as e:
        return str(e)
    except KeyboardInterrupt:
        # The terminal's Ctrl-C went to the host too, which ends as with SIGTERM.
        return stop_problem(proc)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def main():
    binary = sys.argv[1]
    secure = '--https' in sys.argv
    h3 = secure and '--h3' in sys.argv
    ipv6 = '--ipv6' in sys.argv
    tls = None
    if not ntp_peer.available():
        print('SKIP: chronyd not installed')
        sys.exit(77)
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    ntp_peer.own_run_chrony()
    tmp = run_dir.make('hello-linux')
    dns = own_resolver(tmp)
    peer = ntp_peer.Chronyd('127.0.0.1', '127.0.0.1')
    # Pages twice the default size (the twin measures what a page size changes).
    args = [binary, '--port', '8080', '--arena-page', '8192']
    if secure:
        args += ['--https-port', '8443']
    if '--keep' in sys.argv:
        problem = keep(args, secure, h3, ipv6)
        peer.stop()
        dns.terminate()
        dns.wait(timeout=10)
        sys.exit('hello_linux FAILED: ' + problem if problem else 0)
    page_problem = check_page_option(binary) or check_descriptor_limit(binary)
    if page_problem:
        sys.exit('hello_linux FAILED: ' + page_problem)
    event_log = '--event-log' in sys.argv
    proc = subprocess.Popen(args, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE if event_log else subprocess.STDOUT, text=True)
    capture = tcp_control.Capture(8443) if secure else None
    problem = None
    hosts = ['127.0.0.1'] + (['::1'] if ipv6 else [])
    try:
        shown = wait_serving(proc, secure, h3, ipv6)
        # Nagle's algorithm would hold an answer's end until the client's delayed ACK.
        at_once = listener_options.nodelay(proc.pid)
        if at_once != {port: True for port in ((8080, 8443) if secure else (8080,))}:
            raise RuntimeError('TCP_NODELAY by listening port: %r' % at_once)
        time_problem = check_time()
        if time_problem:
            raise RuntimeError(time_problem)
        if secure:
            fingerprint, pin = self_signed_check.identity(shown)
            trusted = self_signed_check.trust('127.0.0.1', 8443, fingerprint,
                                              run_dir.make('hello-linux'))
            if isinstance(trusted, str):
                raise RuntimeError(trusted)
            pem, tls = trusted
            print('hello_linux: the served certificate is the one printed, %s' % fingerprint)
            problem = self_signed_check.check_curl(
                '127.0.0.1', 8443, [(p, s, b) for p, s, b in CHECKS], pem, pin,
                lambda s: print('hello_linux: ' + s))
            if problem is None:
                problem = self_signed_check.check_cert_route(
                    fingerprint, pin, lambda path: get(8443, path, tls, name='127.0.0.1'))
            if problem is None:
                problem = self_signed_check.check_post(
                    '127.0.0.1', 8443, pem, pin, lambda s: print('hello_linux: ' + s),
                    lambda path: get(8080, path))
            if problem is None and h3:
                problem = check_h3(hosts, pem, pin, tls)
            if problem is None and h3:
                curl_h3 = h3_fetch.curl_h3()
                if curl_h3 is None:
                    skipped.append('curl with HTTP/3 is not built (tools/interop/'
                                   'fetch-curl-h3.sh, decision 0222)')
                else:
                    problem = h3_fetch.check_curl(
                        curl_h3, hosts, 8443, CHECKS, pem, pin,
                        lambda s: print('hello_linux: ' + s),
                        run_dir.make('hello-linux'))
            if problem:
                raise RuntimeError(problem)
        ports = [(8080, None)] + ([] if tls is None else [(8443, tls)])
        for host in hosts:  # with --ipv6, ::1 reaches each port's one dual-stack listener
            for port, scheme in ports:
                name = ('https' if scheme else 'http') + ' on ' + host
                for path, status, body in CHECKS:
                    got = get(port, path, scheme, name=host, host=host)
                    if got[0] != status or (body is not None and got[1] != body):
                        raise RuntimeError('GET %s (%s): %r, wanted %r %r' %
                                           (path, name, got[:2], status, body))
                    dated = date_problem(got[2])
                    if dated:
                        raise RuntimeError('GET %s (%s): %s' % (path, name, dated))
                    print('hello_linux: GET %s %d (%s)' % (path, status, name))
        fail_problem = check_fail('--error-page' in sys.argv)
        if fail_problem:
            raise RuntimeError(fail_problem)
        done_at = datetime.datetime.now(datetime.timezone.utc)
        if secure:
            load_problem = self_signed_check.h2_load('127.0.0.1', 8443, pem, pin)
            if load_problem:
                raise RuntimeError(load_problem)
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=10)
        if code != 0:
            raise RuntimeError('exit status %d after SIGTERM, wanted 0' % code)
        if secure:
            exit_lines = proc.stdout.read()
            pool_problem = check_h2_connections(exit_lines, self_signed_check.h2_runs)
            if not pool_problem:
                pool_problem = check_h2_buffers(exit_lines)
            if pool_problem:
                raise RuntimeError(pool_problem)
        if event_log:
            logged = proc.stderr.read()
            log_problem = check_plain_log(logged, done_at)
            if not log_problem and secure:
                # The load follows check_fail, whose last request is GET / over HTTP/1.1.
                log_problem = self_signed_check.check_h2_load_log(
                    log_lines.undecorated(logged).splitlines(),
                    r' http 127\.0\.0\.1 GET / HTTP/1\.1 200 ')
                if not log_problem:
                    print('hello_linux: the HTTP/2 load logged %d handshakes for its %d '
                          'requests' % (self_signed_check.H2_LOAD_RUNS,
                                        self_signed_check.H2_LOAD_REQUESTS))
            if not log_problem:
                log_problem = check_terminal_log(args)
            if not log_problem:
                log_problem = check_stalled_stderr(args)
            if not log_problem:
                log_problem = check_gone_stderr(args)
            if log_problem:
                raise RuntimeError(log_problem)
        if secure:
            deaf_problem = check_deaf_h2(args)
            if deaf_problem:
                raise RuntimeError(deaf_problem)
    except (RuntimeError, subprocess.TimeoutExpired) as e:
        problem = str(e)
    finally:
        if capture:
            capture.stop()
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        peer.stop()
        dns.terminate()
        dns.wait(timeout=10)
    problem = problem or (capture.problem() if capture else None)
    if problem:
        if capture:
            print('--- TCP controls before application cleanup ---\n' + capture.evidence(problem))
        print_failure_output(proc, event_log)
        sys.exit('hello_linux FAILED: ' + problem)
    if skipped:
        for why in skipped:
            print('SKIP: ' + why)
        sys.exit(77)
    print('hello_linux ok')


if __name__ == '__main__':
    main()
