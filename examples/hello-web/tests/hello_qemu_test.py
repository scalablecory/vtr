#!/usr/bin/env python3
"""hello-web's UEFI image on QEMU in an unprivileged network namespace (ctest
hello_web_qemu): dnsmasq on tap0 leases the address and names itself the DNS server, and
answers pool.ntp.org with the host's address, where chronyd serves its local clock
(ntp_peer.py: a real NTP peer for web::ntp). In order:

1. boot: the serial console's ready line, its time since power-on recorded (the boot
   time); GET / is the greeting, GET /items/1 an item, GET /items/9 404; GET /fail and
   /fail/plain are 500 (with --error-page the page, the trace of the throw named and
   classed from the image's embedded table; else bare),
   and the image serves the next request on that connection and on a new one;
2. GET /now: the firmware RTC's time, JSON with "quality":"rtc" and no Date, until the
   image's NTP clock is set from chronyd (503 with Retry-After instead while there is no
   time), then NTP's, "synchronized" with its stratum, offset and age, within 2 s of the
   host's, and a Date field; GET /ntp shows the source and at most one step (the clock
   started at the firmware's RTC); GET / for a browser is the dashboard (dashboard.html,
   text/html), GET /stability its JSON record, GET /metrics the host's counters, GET
   /log.js the log panel's script, and GET /log the live log's first events (each named
   for its level, its data a console line);
3. chronyd and dnsmasq stopped: GET /now is still NTP's time (the clock's holdover).

With --memory (hello_web_qemu), after step 3 and 3 s idle GET /metrics' memory gauges
(decision 0116 amendment A3): the page heap's pages held, the default pool's chunks, every
host and service pool listed in order with its buffers held, and the request arenas back
to their spare, are checked and printed.

With --https (hello_web_qemu: hello.cpp passes web::https{} without credentials and web::h2{}), step
1 first checks the certificate the image made (self_signed_check.py): the one whose fingerprint the
console printed last, naming the leased address; GETs /, /items/1 and /items/9 through curl pinning
the printed key, over HTTP/1.1 and over HTTP/2; /cert; and POSTs an item as JSON over each (201,
read back over HTTP), a bad one (400, its problem) and a text body (415). Then it GETs the same over
HTTPS on 443 (TLS 1.3, verified against that certificate alone), the same answers from the same
table, and step 2 /now over HTTPS too; with --display the event log has a handshake line for each
ALPN.

With --mdns NAME (hello.cpp passes web::mdns), step 1 waits for the mDNS ready line
instead ("ready: NAME.local serving HTTP at ..."), and finds the address by resolving
NAME.local with an mDNS query (cross-checked with dig to port 5353), not from the console;
DNS-SD (dig to port 5353) names NAME as `_http._tcp` on port 80, and with --https as
`_https._tcp` on 443.

With --ipv6 (hello.cpp passes web::ipv6), tap0 has HOST_ADDR6 too and dnsmasq advertises
its prefix for SLAAC with the Other flag and answers stateless DHCPv6 with itself as the
DNS server; pool.ntp.org has an AAAA record of HOST_ADDR6 (asked first) and chronyd serves
there too. The image's SLAAC address is read from its console line; GET / with curl -6 to
it is the greeting; the mDNS name's AAAA records hold it (asked over IPv4 and over IPv6)
and its A record is the lease; /now's source is HOST_ADDR6. With --https too, step 1 waits
for the SLAAC address and the certificate reissued for it, and that certificate verifies
for the SLAAC address: curl over HTTP/1.1 and HTTP/2 to it, pinning the key.

With --dns6-only too (hello_web_qemu_dns6), DHCPv4 names no DNS server (dnsmasq sends no
option 6, its log shows), so DHCPv6's is the image's only one: step 1's routes over HTTP,
then step 2's /now with its source HOST_ADDR6, which the image found through DHCPv6's
server alone; the rest is not run. With --dns6-late instead (hello_web_qemu_dns6_late), as
--dns6-only, but dnsmasq sends no RA and answers no DHCPv6 until the routes have answered: the
lease is bound first, so only the host's IPv6 hook tells the NTP part of the server.

With --dns4-only instead of --ipv6 (hello_web_qemu_dns4: the image passes web::ipv6, the lab
has no IPv6, so no RA and no DHCPv6), the lease's DNS server is the image's only one, learnt
through the host's address hook alone: step 1's routes over HTTP, then step 2's /now with its
source HOST_ADDR; the rest is not run.

With --mdns-conflict too (hello_web_qemu_mdns_conflict, with --mdns NAME and --https, an IPv4-only
lab), another responder on tap0 holds NAME.local's A record before the image boots (mdns_rival.py,
from HOST_ADDR), so the image's responder takes NAME-2 once it has the lease: step 1 waits for the
fresh ready line by NAME-2 (after the one by NAME, if the image served it from its IPv6 link-local
address first), finds the address by resolving NAME-2.local, and checks what hello_web_twin's
conflict case does (mdns_rival.check_renamed: the leaf reissued for NAME-2.local, verified by that
name, the old name refused) and that the console has one ready line per name served; the rest is not
run. Without it, an --mdns run ends by checking that the console has one ready line, by NAME.

With --error-page (hello_web_qemu: hello.cpp passes web::error_page), /fail and
/fail/plain are the error page; without it a bare 500.

With --display DEVICE (hello_web_qemu: hello.cpp passes web::event_log), QEMU has that display
device (q35's `VGA,xres=W,yres=H`, AArch64's `ramfb`), and at the end, with the console quiet: the
event log's lines are on the console (the lease, each request, the NTP pool's lookup, the source
added, the time from the RTC stamped with that time marked `~HH:MM:SS.cc`, and one move from it to
NTP's, under 3 s), and QEMU's screendump (through its monitor) is the text grid those coloured
console lines draw (tools/test-runner/screen_text.py's console replay), pixel for pixel, its status
line read back and matched to STATUS_LINE (the clock's offset under a second shown, not "ntp not
synchronized"). --save-screen PNG (or $VTR_SAVE_SCREEN_DIR) keeps the screendump, and a copy zoomed
twice beside it.

With --h3 too (hello_web_qemu: hello.cpp passes web::h3{}), after the certificate's checks:
aioquic (h3_fetch.py, h3_client.py) GETs /, /items/1, /items/9, /metrics and the dashboard
over HTTP/3 on UDP 443 on one connection, pinning the printed key; port 80 announces
`h3=":443"; ma=86400, h2=":443"; ma=86400` by Alt-Svc and TCP 443 `h3=":443"; ma=86400`;
and a client follows Alt-Svc from curl's HTTP/2 answer to HTTP/3 for the same body. Then
decision 0222's curl (`--http3-only`, h3_fetch.check_curl) GETs the checks' paths on one
QUIC connection, each answer `%{http_version}` 3, and follows Alt-Svc from HTTPS over TCP
to HTTP/3 (`--alt-svc`). Without that curl every other check runs and the test then exits
77 (skipped).

usage: hello_qemu_test.py IMAGE [--arch x86_64|aarch64] [--https [--h3]] [--mdns NAME] [--ipv6]
                          [--dns6-only | --dns6-late | --dns4-only] [--mdns-conflict]
                          [--error-page] [--image-https (image selects TLS, independent of probes)]
                          [--display DEVICE] [--save-screen PNG]
                          [--cpu MODEL]   (QEMU's; the tests that import this one take it too)
                          [--expect TEXT]...   (each on the console once the image is ready)
                          [--no-rtc WHY]   (the machine takes the time from its host, not the
                          RTC, and has none for that reason: the log says so, /now never
                          gives a time before NTP's, whose first step is years)
                          [--now-before-lease DATE]   (QEMU's RTC at DATE, which the clock
                          refuses, and no DHCP server until /now has answered 503 at the
                          link-local address; then the lease and NTP's time: nothing else)
"""
import http.client
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
sys.path.insert(0, HERE)
import netns  # noqa: E402
import mdns_rival  # noqa: E402
import ntp_peer  # noqa: E402
import qemu_run  # noqa: E402
import self_signed_check  # noqa: E402
import h3_fetch  # noqa: E402

HOST_ADDR = '192.168.100.1'
HOST_ADDR6 = 'fd00:76:74::1'  # a unique local prefix (RFC 4193) for the lab's /64
NET6 = 'fd00:76:74::/64'
READY = re.compile(r'ready: serving HTTP on http://([0-9.]+)/ at (\d+) ms since power-on')
MDNS_READY = r'ready: %s\.local serving HTTP(?: and HTTPS)? at (\d+) ms since power-on'
# The UEFI host's line for each IPv6 address that became usable (host_ipv6.hpp's
# ipv6_console_line: change both); the SLAAC one is on the lab's prefix.
SLAAC_LINE = re.compile(r'IPv6 address (fd00:76:74:0:[0-9a-f:]+) at (\d+) ms since power-on')
# The display's status line: web_host::format_status
# (platforms/web-host/common/include/vtr/web_host/status_line.hpp): change both.
#   The run reads it at the end, after the clock was set: the clock's UTC (the uptime
#   before), checked against the host's (TimedStatus), the stratum at the last
#   adjustment, the clock's offset after it, bounded under a
#   second (chronyd on the host is the only source, so it is near zero: a step's size here
#   is the bug of showing the adjustment, not the offset), its age, and the server it was
#   made from, chronyd's address, which TimedStatus requires wherever the display's columns
#   hold it (on q35's VGA at 1280 pixels, not AArch64's ramfb at 800).
STATUS_LINE = re.compile(
    r'vtr  192\.168\.100\.\d+  (?P<utc>[0-2]\d:[0-5]\d:[0-5]\d) UTC  requests (\d+)  '
    r'ntp(?: stratum \d+)?  offset -?(?:\d{1,3} ns|\d{1,3}\.\d{3} (?:us|ms))  '
    r'synced \d+ s ago(?P<server> from (?:192\.168\.100\.1|fd00:76:74::1))?$')
# The columns of " from SERVER" (either server the line may name: both are as long).
STATUS_SERVER_COLUMNS = len(' from 192.168.100.1')
# How far the status line's UTC may be behind the host's when read: the paint task's status
# period (1 s), the console's quiet wait and the screendump.
STATUS_BEHIND_S = 15


class TimedStatus:
    """STATUS_LINE whose UTC is the host's (chronyd serves the host's clock), at most
    STATUS_BEHIND_S behind it, naming its server wherever the display's `columns` hold it:
    what screen_text.check matches the status line with."""
    pattern = STATUS_LINE.pattern

    def __init__(self, columns):
        self.problem = None
        self.columns = columns

    def match(self, text):
        found = STATUS_LINE.match(text)
        if not found:
            return None
        if not found.group('server') and len(text) + STATUS_SERVER_COLUMNS <= self.columns:
            self.problem = ('the status line names no server, with room for it in %d columns: '
                            '%r' % (self.columns, text))
            return None
        now = time.gmtime()
        h, m, s = (int(v) for v in found.group('utc').split(':'))
        behind = (now.tm_hour * 3600 + now.tm_min * 60 + now.tm_sec - (h * 3600 + m * 60 + s)) \
            % 86400
        if behind > STATUS_BEHIND_S and behind < 86400 - 2:
            self.problem = 'the status line\'s %s UTC is %d s behind the host\'s' % (
                found.group('utc'), behind)
            return None
        return found
# A request line's peer: this host, on HOST_ADDR, on HOST_ADDR6 or its link-local address
# (the clients reach vtr.local over either family with --ipv6).
PEER = r'(?:192\.168\.100\.1|fd00:76:74::1|fe80::[0-9a-f:]+)'
NOW_503_LINE = r' W http ' + PEER + r' GET /now HTTP/1\.1 503 '  # when the run saw a 503
# When the run saw /now answer with the RTC's time: that request's line, stamped with it
# (log::write_approximate_timestamp: `~HH:MM:SS.cc`).
NOW_RTC_LINE = (r'^~[0-2]\d:[0-5]\d:[0-5]\d\.\d\d I http ' + PEER +
                r' GET /now HTTP/1\.1 200 ')
# The RTC's time, the line stamped with it (marked), until NTP's; and with --no-rtc.
RTC_LINE = (r'^~[0-2]\d:[0-5]\d:[0-5]\d\.\d\d I ntp  time from the RTC: '
            r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ, not synchronized$')
NO_RTC_LINE = r' W ntp  no time from the host \(%s\): no time until NTP\'s$'
# The event log's lines the run must have put on the console (SGR codes removed); the
# pool's source is HOST_ADDR, or with --ipv6 HOST_ADDR6 (its AAAA record asked first).
LOG_LINES = [
    r' I dhcp address 192\.168\.100\.\d+, DNS server 192\.168\.100\.1$',
    r' I http ' + PEER + r' GET / HTTP/1\.1 200 ',
    r' N http ' + PEER + r' GET /items/9 HTTP/1\.1 404 ',
    r' E http ' + PEER + r' GET /fail HTTP/1\.1 threw: 500 ',
    r' I dns  pool\.ntp\.org → %(source)s$',
    r' I ntp  %(source)s added from the pool$',
    RTC_LINE,
    NOW_503_LINE,
    NOW_RTC_LINE,
    r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} I http ' + PEER + r' GET /now HTTP/1\.1 200 ',
    r' I http ' + PEER + r' GET /ntp HTTP/1\.1 200 ',
]
# With --mdns, the responder's states, and the set it advertises with the lease's address
# added (A first, so it is the set's first line) as the cause of a probing; with --ipv6,
# the addresses and DHCPv6's DNS server, and the sets in full with the ULA SLAAC address
# added (address_sets).
MDNS_LOG_LINES = [r' I mdns vtr\.local advertises 192\.168\.100\.\d+ \(1 of \d+, added\)\n'
                  r'(?:[^\n]* [IW] mdns vtr\.local (?:no longer )?advertises [^\n]*\n)*'
                  r'[^\n]* I mdns vtr\.local probing$',
                  r' I mdns vtr\.local announcing$', r' I mdns vtr\.local serving$']
IPV6_LOG_LINES = [r' I net  IPv6 address fe80::[0-9a-f:]+$',
                  r' I net  IPv6 address fd00:76:74:0:[0-9a-f:]+$',
                  r' I dhcp DHCPv6 DNS server fd00:76:74::1$',
                  lambda plain: address_sets(plain)]  # noqa: F821 (defined below)
ULA = re.compile(r'^fd00:76:74:0:[0-9a-f:]+$')
# A line of the set the responder advertises after a change (event_log.hpp's
# address_lines): the address, its place in the set, and whether the change gained it.
SET_LINE = re.compile(r' [IW] mdns vtr\.local advertises (\S+) \((\d+) of (\d+)(, added)?\)$',
                      re.MULTILINE)


def address_sets(plain):
    """The responder's address lines: each set numbered 1 to its size with no line missing,
    the ULA SLAAC address marked added in one, and the last set holding every address the
    console says the image has (the lease's and each IPv6 one). Why not, or None."""
    sets, current = [], None
    for address, place, size, added in SET_LINE.findall(plain):
        place, size = int(place), int(size)
        if place == 1:
            current = []
            sets.append((size, current))
        elif current is None or place != len(current) + 1:
            return 'an mDNS address set is missing a line before %s (%d of %d)' % (
                address, place, size)
        current.append((address, bool(added)))
    for size, lines in sets:
        if len(lines) != size:
            return 'an mDNS address set of %d has %d lines: %r' % (size, len(lines), lines)
    if not any(added and ULA.match(a) for _, lines in sets for a, added in lines):
        return 'no mDNS address set marks the ULA SLAAC address added'
    lease = re.findall(r' I dhcp address (192\.168\.100\.\d+),', plain)
    has = set(lease[-1:] + re.findall(r' I net  IPv6 address ([0-9a-f:]+)$', plain,
                                      re.MULTILINE))
    last = set(a for a, _ in sets[-1][1])
    if last != has:
        return 'the last mDNS address set is %s, the image has %s' % (sorted(last), sorted(has))
    return None
# With --https, a handshake for each version curl and Python asked for, and curl's HTTP/2
# requests named as such.
HTTPS_LOG_LINES = [r' I tls  handshake, ALPN h2$', r' I tls  handshake, ALPN http/1\.1$',
                   r' I http ' + PEER + r' GET /items/1 HTTP/2 200 ',
                   r' N http ' + PEER + r' GET /items/9 HTTP/2 404 ',
                   r' I http ' + PEER + r' POST /items HTTP/2 201 ',
                   r' I http ' + PEER + r' POST /items HTTP/1\.1 201 ']
# The clock starts at the firmware's RTC (UTC, QEMU's default), which counts whole seconds:
# NTP's first adjustment, a step or a slew, is that truncation, under 3 s, and its line
# says the clock moved from the RTC's time (host_events::ntp_adjusted). A later step, if
# any, is as small.
SMALL = r'-?(?:\d{1,3} ns|\d{1,3}\.\d{3} (?:us|ms)|[0-2]\.\d{3} s)$'
MOVED_LINE = r' I ntp  clock moved from the RTC\'s time to NTP\'s by '
SMALL_STEP = re.compile(r' I ntp  clock stepped by ' + SMALL)
SMALL_MOVE = re.compile(MOVED_LINE + SMALL)


def get(addr, path, tls=None, fields=()):
    """(status, body) of GET path, over HTTPS when `tls` is an ssl context, or (None,
    error); with `fields`, (status, body, {field: value or None})."""
    got = _get(addr, path, tls)
    if not fields:
        return got[:2]
    return got[0], got[1], {f: (got[2].getheader(f) if got[2] else None) for f in fields}


def _get(addr, path, tls, headers=None):
    """(status, body, response) of GET path, with `headers` beside Host, or (None, error,
    None)."""
    if tls is None:
        c = http.client.HTTPConnection(addr, 80, timeout=20)
    else:
        c = http.client.HTTPSConnection(addr, 443, timeout=20, context=tls)
    try:
        if tls is not None:
            # The self-signed certificate names the leased address: verified as that.
            raw = socket.create_connection((addr, 443), timeout=20)
            c.sock = tls.wrap_socket(raw, server_hostname=addr)
        c.request('GET', path, headers={'Host': 'vtr.local', **(headers or {})})
        r = c.getresponse()
        return r.status, r.read().decode('utf-8', 'replace'), r
    except (OSError, http.client.HTTPException) as e:
        return None, str(e), None
    finally:
        c.close()


# The schemes check_time saw /now answer 503 on (no time: an RTC that failed), and those it
# saw answer with the RTC's time: an image whose ready line comes after its clock is set
# (hello_web's mDNS ready line waits out probing, the NTP pool does not) shows neither to
# the run, and its log has no such line.
UNSYNCED_SEEN = []
RTC_SEEN = []
# How far the RTC's time may be from the host's (s): QEMU's RTC gives whole seconds.
RTC_SLACK_S = 3.0


def check_time(addr, tls, source):
    """GET /now until the image's NTP clock is set (the RTC's time without Date until then,
    or 503 with Retry-After with none), then NTP's time with Date, and /ntp, whose source is
    `source` (an address): why it is wrong, or None."""
    shown = ('[%s]:123' if ':' in source else '%s:123') % source
    name = 'https' if tls else 'http'
    deadline = time.monotonic() + 30
    while True:
        status, body, fields = get(addr, '/now', tls, ('Retry-After', 'Date'))
        quality = ntp_peer.now_quality(body) if status == 200 else None
        if status == 200 and quality is not None and quality.startswith('synchronized stratum '):
            break
        if status == 200:
            if '--no-rtc' in sys.argv:
                return 'GET /now (%s) before NTP, with the RTC refused: %r' % (name, body)
            # The RTC's: QEMU's, the host's own time to a second, and no Date.
            late = ntp_peer.time_problem(body, slack=RTC_SLACK_S, source='rtc')
            if late or fields['Date'] is not None:
                return 'GET /now (%s) before NTP: %s, Date %r' % (name, late, fields['Date'])
            RTC_SEEN.append(name)
        else:
            retry = fields['Retry-After']
            if status != 503 or retry is None or int(retry) < 1 or fields['Date'] is not None:
                return 'GET /now (%s): %r %r, wanted 503 with Retry-After, no Date' % (
                    name, (status, body), fields)
            UNSYNCED_SEEN.append(name)
        if time.monotonic() > deadline:
            return 'GET /now (%s): not NTP\'s time after 30 s: %r' % (name, body)
        time.sleep(0.5)
    # The offset is what NTP's last adjustment left, not the first step from the RTC's time
    # (decision 0108 amendment A5): within the default slack.
    late = ntp_peer.time_problem(body)
    if late:
        return late
    if fields['Date'] is None:
        return 'GET /now (%s): no Date with the clock set' % name
    status, page = get(addr, '/ntp', tls)
    # The clock seeded from the RTC: one small step, or none (a slew set it).
    if (status != 200 or not re.search(r'  steps [01]  ', page) or
            '\n%s ' % shown not in page):
        return 'GET /ntp (%s): %r' % (name, (status, page))
    print('hello_qemu: GET /now 200 %s (%s); /ntp shows the source %s, %s' %
          (body.strip(), name, shown, re.search(r'steps \d+', page).group(0)))
    return None


# What hello_web's error page holds for each failing route: /fail raises a vtr::failure and
# wraps it in its own order_failed (std::throw_with_nested), shown first, the failure
# under "caused by" (decision 0107 item 8); /fail/plain throws the application's own
# exception; each exception has the trace of its throw, its frames and the type named from
# the image's embedded table (decision 0107 item 10), and the page the image line
# tools/symbolize/symbolize.py reads.
PAGE_PARTS = {
    '/fail': ('<title>500 Internal Server Error</title><style>', 'exception: order_failed\n',
              'what: the order could not ship\n',
              'caused by: vtr::state_conflict\ncode: out of range\nwhat: out of range\n'
              'trace (the throw first):\n<span class="platform">'),
    '/fail/plain': ('<title>500 Internal Server Error</title><style>', 'exception: oops\n',
                    'what: &lt;oops&gt; &amp; &quot;why&quot;\n',
                    'trace (the throw first):\n<span class="platform">'),
}
# Each page's image line, and the frames that name the route's functions, each classed by
# the image's table (decision 0107 item 10a): the application's starred in a shaded span,
# the platform's muted (inside the trace's platform span), under the legend. /fail's
# order_failed left fail's coroutine: its awaited frames are fail's (the application's),
# then the router's through to the detached task that runs the connection (the
# platform's), and its cause follows. The cause, a raise, is vtr::raise's own frame first
# (the platform's), then the application's take() and the coroutine ship's that called it
# (the table names them by their arguments elided); after the machine frames, the
# coroutine it left first, ship's, then one line for the awaited frames the trace above
# holds too (examples/hello-web/sim/twin_test.cpp, fail_outer to fail_awaited: change
# both). The plain throw's first frame is fail_plain()'s, the application's.
PAGE_IMAGE = re.compile(r'^image: build [0-9a-f]{40} at 0x[0-9a-f]{16}$', re.M)
APP = r'<span class="app">  #%s \* 0x[0-9a-f]+ %s</span>$'
LEGEND = "</span>  (* the application's frames; the others are the platform's)\n"
PAGE_NAMED = {
    '/fail': (re.compile(r'^<span class="platform">  #0 0x[0-9a-f]+ vtr::raise&lt;\.\.\.&gt;'
                         r'\(\.\.\.\)\+0x[0-9a-f]+$', re.M),
              re.compile(r'^' + APP % ('1', r'take\(\.\.\.\)\+0x[0-9a-f]+'), re.M),
              re.compile(r'^' + APP % ('2', r'ship\(\.\.\.\)\+0x[0-9a-f]+'), re.M),
              re.compile(r'^' + APP % (r'\d+', r'fail\(\.\.\.\) \(awaited\)') + r'\n'
                         r'  #\d+ 0x[0-9a-f]+ vtr::web::router&lt;\.\.\.&gt;::pull_body\(\.\.\.\)'
                         r' \(awaited\)\n(?:  #\d+ 0x[0-9a-f]+ \S.* \(awaited\)\n)*'
                         r'  #\d+ 0x[0-9a-f]+ vtr::detail::run_detached\(\.\.\.\) \(awaited\)\n'
                         r'</span>caused by: vtr::state_conflict\n', re.M),
              re.compile(r'^' + APP % (r'\d+', r'ship\(\.\.\.\) \(awaited\)') + r'\n'
                         r'  \([1-9]\d* awaited frames as above\)\n'
                         + re.escape(LEGEND), re.M)),
    '/fail/plain': (re.compile(r'^<span class="platform">'
                               + APP % ('0', r'fail_plain\(\)\+0x[0-9a-f]+'), re.M),
                    re.compile(re.escape(LEGEND))),
}

# The page the image embeds (decision 0116 item 1).
DASHBOARD = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'dashboard.html')


def check_dashboard(addr, tls):
    """GET / for a browser (Accept: text/html first) is the dashboard, byte for byte, as
    text/html; GET /stability is its JSON record: why not, or None."""
    with open(DASHBOARD, encoding='utf-8') as f:
        page = f.read()
    browser = 'text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8'
    got = _get(addr, '/', tls, {'Accept': browser})
    if got[0] != 200 or got[1] != page or got[2].getheader('Content-Type') != \
            'text/html; charset=utf-8':
        return 'GET / for a browser: %r, not the dashboard' % ((got[0], got[1][:80]),)
    got = _get(addr, '/stability', tls, {'Accept': 'application/json'})
    if got[0] != 200 or not re.match(r'\{("tau0_s":[0-9.e+-]+,)?"samples":\d+,"series":\d+,'
                                     r'"points":\[', got[1]):
        return 'GET /stability: %r' % ((got[0], got[1][:200]),)
    stability = got[1]
    # /metrics (amendment A1): the native stack's counters too, and the TLS part's, the
    # handshakes counting this one over HTTPS; the DHCP client's, with the lease it holds
    # acknowledged; the mDNS responder's, with its name probed and announced; the requests
    # by version and status class, with this test's earlier 200s over HTTP/1.1; HTTP/3's
    # row and its service's counters, its slots served (amendment A6).
    got = _get(addr, '/metrics', tls, {'Accept': 'application/json'})
    found = re.match(r'\{"uptime_s":[0-9.e+-]+,"http":\{"connections":(\d+),.*"requests":(\d+),'
                     r'.*"routes":\{[^{}]*\},"requests":\{"http1":\{"1xx":0,"2xx":[1-9]\d*,'
                     r'"3xx":\d+,"4xx":\d+,"5xx":\d+,"bad_requests":0\},"http2":\{[^{}]*'
                     r'"bad_requests":0\},"http3":\{[^{}]*"bad_requests":0\},'
                     r'"unknown":\{"refused":0\}\},'
                     r'"tls":\{"handshakes":(\d+),[^{}]*\},'
                     r'"h3":\{"connections":\d+,[^{}]*"slot_refusals":0,[^{}]*\},'
                     r'"ip":\{"rx_frames":'
                     r'[1-9]\d*,.*\},"tcp":\{"segments_in":[1-9]\d*,.*\},'
                     r'"dhcp":\{"discovers":[1-9]\d*,"offers":[1-9]\d*,"requests":[1-9]\d*,'
                     r'"acks":[1-9]\d*,[^{}]*\},"mdns":\{"queries":\d+,[^{}]*"probes":[1-9]\d*,'
                     r'"announcements":[1-9]\d*,[^{}]*\},"memory":\{"page_heap":\{.*\}\}$',
                     got[1])
    if got[0] != 200 or not found or int(found.group(2)) < 2 or \
            (tls and int(found.group(3)) < 1):
        return 'GET /metrics: %r' % ((got[0], got[1][:300]),)
    metrics = got[1]
    got = _get(addr, '/log.js', tls)
    if got[0] != 200 or "new EventSource('/log')" not in got[1] or \
            got[2].getheader('Content-Type') != 'text/javascript; charset=utf-8':
        return 'GET /log.js: %r' % ((got[0], got[1][:80]),)
    events = read_log(addr, tls, LOG_EVENTS)
    if isinstance(events, str):
        return events
    print('hello_qemu: GET / is the dashboard (%d bytes); /stability %s; /metrics %s; /log %r' %
          (len(page.encode('utf-8')), stability[:60], metrics[:80], events[0]))
    return None


# How many events check_dashboard reads from /log: the ring holds the boot's lines by then.
LOG_EVENTS = 3
# An event of the live log (amendments A2 and A4): named for its level, its id the line's
# sequence number in the feed, its data a console line.
LOG_EVENT = re.compile(r'event:(debug|info|notice|warning|err)\nid:(\d+)\ndata:([^\n]+)\n\n')


def read_log(addr, tls, count):
    """The first `count` events of GET /log (text/event-stream, chunked), as (name, data)
    pairs, the stream then closed by this side; or why not. Their ids must count up by
    one from the first."""
    if tls is None:
        c = http.client.HTTPConnection(addr, 80, timeout=20)
    else:
        c = http.client.HTTPSConnection(addr, 443, timeout=20, context=tls)
        raw = socket.create_connection((addr, 443), timeout=20)
        c.sock = tls.wrap_socket(raw, server_hostname=addr)
    try:
        c.request('GET', '/log', headers={'Host': 'vtr.local', 'Accept': 'text/event-stream'})
        r = c.getresponse()
        if r.status != 200 or r.getheader('Content-Type') != 'text/event-stream':
            return 'GET /log: %r %r' % (r.status, r.getheader('Content-Type'))
        text = ''
        while len(LOG_EVENT.findall(text)) < count:
            line = r.readline()
            if not line:
                return 'GET /log ended after %r' % text[:300]
            text += line.decode('utf-8', 'replace')
        events = LOG_EVENT.findall(text)
        if not text.startswith('event:') or len(text) != sum(
                len(m.group(0)) for m in LOG_EVENT.finditer(text)):
            return 'GET /log: not only level events: %r' % text[:300]
        ids = [int(e[1]) for e in events]
        if ids != list(range(ids[0], ids[0] + len(ids))):
            return 'GET /log: ids not consecutive: %r' % ids
        return [(e[0], e[2]) for e in events]
    except (OSError, http.client.HTTPException) as e:
        return 'GET /log: %s' % e
    finally:
        c.close()


def check_fail(addr, error_page):
    """For /fail and /fail/plain: GET it then GET /items/0 on one connection, then GET / on
    a new one: why it is wrong, or None. With `error_page` (hello.cpp passes
    web::error_page) each is the page (PAGE_PARTS), its image line and the route's
    function named in its trace (PAGE_IMAGE, PAGE_NAMED); without it a bare 500."""
    for path, parts in PAGE_PARTS.items():
        c = http.client.HTTPConnection(addr, 80, timeout=20)
        try:
            c.connect()
            connected = c.sock
            # Reusing HTTPConnection alone allows a transparent reconnect after a 500.
            c.auto_open = False
            c.request('GET', path, headers={'Host': 'vtr.local'})
            r = c.getresponse()
            status, body = r.status, r.read().decode('utf-8', 'replace')
            if c.sock is not connected:
                return 'GET %s: closed its connection after the 500' % path
            c.request('GET', '/items/0', headers={'Host': 'vtr.local'})
            r = c.getresponse()
            after = r.status, r.read().decode('utf-8', 'replace')
            if c.sock is not connected:
                return 'GET /items/0 after %s: changed its connection' % path
        except (OSError, http.client.HTTPException) as e:
            return 'GET %s, then /items/0 on its connection: %s' % (path, e)
        finally:
            c.close()
        if status != 500:
            return 'GET %s: %r, wanted 500' % (path, status)
        if error_page:
            for part in parts:
                if part not in body:
                    return 'GET %s: the page lacks %r:\n%s' % (path, part, body)
            for want in (PAGE_IMAGE, *PAGE_NAMED[path]):
                if not want.search(body):
                    return 'GET %s: the page lacks a line matching %r:\n%s' % (
                        path, want.pattern, body)
        elif body:
            return 'GET %s: a body %r without the error page' % (path, body[:200])
        if after != (200, '{"id":0,"name":"boot"}'):
            return 'GET /items/0 after %s on its connection: %r' % (path, after)
        if get(addr, '/')[0] != 200:
            return 'GET / on a new connection after %s: not 200' % path
        print('hello_qemu: GET %s 500 (%s), then served on the same and a new connection' %
              (path, 'the page' if error_page else 'bare'))
    return None


def slaac_line(out, wait_s=20):
    """The console's SLAAC line (waiting up to WAIT_S for it), or a RuntimeError."""
    deadline = time.monotonic() + wait_s
    while time.monotonic() < deadline:
        found = SLAAC_LINE.search(output(out))
        if found:
            return found
        time.sleep(0.2)
    raise RuntimeError('no SLAAC address on the console')


def wait_reissued(out):
    """Waits until the console printed the certificate reissued for the SLAAC address (its
    lines after the SLAAC line), so the certificate stays the same through the checks."""
    after = slaac_line(out).end()
    deadline = time.monotonic() + 10
    while self_signed_check.identity(output(out)[after:]) is None:
        if time.monotonic() > deadline:
            raise RuntimeError('no certificate printed after the SLAAC address')
        time.sleep(0.2)
    print('hello_qemu: the certificate was reissued for the SLAAC address')


def check_ipv6(out, mdns, lease, secure, tmp):
    """The SLAAC address from the console (waiting up to 20 s for it), GET / to it with
    curl -6; with `secure` the certificate verifying for it, curl over HTTP/1.1 and HTTP/2
    to it pinning the key; and with `mdns` the name's AAAA records (asked over IPv4 and
    over IPv6, as legacy unicast queries) holding it and its A record the lease: why not,
    or None."""
    found = slaac_line(out)
    deadline = time.monotonic() + 20
    slaac, at_ms = found.group(1), int(found.group(2))
    print('hello_qemu: SLAAC address %s at %d ms since power-on' % (slaac, at_ms))
    got = subprocess.run(['curl', '-6', '-sS', '-g', '--max-time', '10',
                          'http://[%s]/' % slaac], capture_output=True, text=True)
    if got.returncode != 0 or got.stdout != 'Hello from vtr!\n':
        return 'curl -6 http://[%s]/: %r %r' % (slaac, got.stdout, got.stderr)
    print('hello_qemu: curl -6 GET / over IPv6 to %s: the greeting' % slaac)
    if secure:
        seen = None
        while seen is None and time.monotonic() < deadline:
            seen = self_signed_check.identity(output(out))  # None on a read cut short
            if seen is None:
                time.sleep(0.2)
        if seen is None:
            return 'no certificate lines on the console'
        fingerprint, pin = seen
        trusted = self_signed_check.trust(slaac, 443, fingerprint, tmp)
        if isinstance(trusted, str):
            return 'HTTPS over IPv6: ' + trusted
        problem = self_signed_check.check_curl(
            '[%s]' % slaac, 443, [('/items/2', 200, '{"id":2,"name":"ship"}')], trusted[0], pin,
            lambda s: print('hello_qemu: over IPv6, ' + s))
        if problem:
            return 'HTTPS over IPv6: ' + problem
    if not mdns:
        return None
    for iface in (None, 'tap0'):
        family = 'IPv6' if iface else 'IPv4'
        aaaa, a = None, None
        while time.monotonic() < deadline + 10:
            aaaa = netns.mdns_query(mdns, qtype=28, iface=iface, every=True) or []
            if slaac in aaaa:
                break
            time.sleep(0.2)
        if slaac not in aaaa:
            return '%s.local AAAA over %s: %r, not %s' % (mdns, family, aaaa, slaac)
        a = netns.mdns_query(mdns, iface=iface)
        if a != lease:
            return '%s.local A over %s: %r, not the lease %s' % (mdns, family, a, lease)
        print('hello_qemu: %s.local over %s: AAAA %s, A %s' % (mdns, family, ' '.join(aaaa), a))
    return None


def dig_mdns(addr, name, qtype):
    """dig's short answer lines for NAME's QTYPE records, asked of the responder at ADDR on
    port 5353 (a legacy unicast query, RFC 6762 6.7)."""
    run = subprocess.run(['dig', '+short', '+time=2', '+tries=2', '-p', '5353', '@' + addr,
                          name, qtype], capture_output=True, text=True)
    return [line for line in run.stdout.splitlines() if line]


class Finished(Exception):
    """A run that checked what its flags ask before the end of main's steps
    (--dns6-only): its problem, or None."""

    def __init__(self, problem):
        super().__init__(problem)
        self.problem = problem


# How long after the console's SLAAC line the responder's set must name the address
# (check_announced_late): its wake is at once, its first probe within 250 ms (RFC 6762 8.1).
LATE_ANNOUNCE_S = 5.0


def check_announced_late(out):
    """--dns6-late's RAs start after vtr.local is served, when the responder waits with
    nothing due: only the host's IPv6 hook (uefi_services' ipv6_changed) wakes it for the
    SLAAC address. Sending it no mDNS packet meanwhile (any would wake it to read the
    addresses again), waits for the console's SLAAC line, then up to LATE_ANNOUNCE_S for the
    responder's set marking that address added and its probing after: why not, or None."""
    address = slaac_line(out).group(1)
    late = re.compile(r' I mdns vtr\.local advertises %s \(\d+ of \d+, added\)\n'
                      r'(?:[^\n]* mdns vtr\.local (?:no longer )?advertises [^\n]*\n)*'
                      r'[^\n]* I mdns vtr\.local probing$' % re.escape(address), re.MULTILINE)
    deadline = time.monotonic() + LATE_ANNOUNCE_S
    while time.monotonic() < deadline:
        if late.search(re.sub(r'\x1b\[[0-9;]*m', '', output(out))):
            print('hello_qemu: the responder probes for %s, which came after vtr.local was '
                  'served' % address)
            return None
        time.sleep(0.2)
    return ('the responder was not told of %s, which came after vtr.local was served (no '
            'address set marking it added, then probing, within %.0f s)' % (
                address, LATE_ANNOUNCE_S))


# --now-before-lease DATE: the RTC's line for an implausible DATE (ntp_seeded's), the guest's
# link-local address (host_ipv6.hpp's console line), and the lease's line.
IMPLAUSIBLE_LINE = r' W ntp  the RTC\'s %sT[0-9:]+Z is implausible: no time until NTP\'s$'
LINK_LOCAL_LINE = re.compile(r'IPv6 address (fe80::[0-9a-f:]+) at \d+ ms since power-on')
LEASE_LINE = re.compile(r' I dhcp address (192\.168\.100\.\d+), DNS server ')


def wait_console(out, pattern, wait_s):
    """The first match of PATTERN (a compiled regex) in the console with SGR codes removed,
    waiting up to WAIT_S for it, or None."""
    deadline = time.monotonic() + wait_s
    while True:
        found = pattern.search(re.sub(r'\x1b\[[0-9;]*m', '', output(out)))
        if found or time.monotonic() > deadline:
            return found
        time.sleep(0.2)


def check_before_lease(out, date, start_dhcp):
    """--now-before-lease's checks, from the ready line on: the image took no time from an
    RTC reading DATE (implausible) and has no lease (no DHCP server yet), so nothing can give
    it a time and /now over its link-local address answers 503 with Retry-After, logged as
    a warning; then `start_dhcp()` starts the lease's server, and /now gives NTP's time at
    the leased address (check_time): why not, or None."""
    if not wait_console(out, re.compile(IMPLAUSIBLE_LINE % re.escape(date), re.M), 5):
        return 'no line saying the RTC\'s %s is implausible' % date
    link_local = wait_console(out, LINK_LOCAL_LINE, 10)
    if not link_local:
        return 'no link-local address on the console'
    if LEASE_LINE.search(output(out)):
        return 'a lease with no DHCP server on the link'
    status, body, fields = get(link_local.group(1) + '%tap0', '/now', None,
                               ('Retry-After', 'Date'))
    retry = fields['Retry-After']
    if status != 503 or retry is None or int(retry) < 1 or fields['Date'] is not None:
        return 'GET /now before any time: %r %r, wanted 503 with Retry-After, no Date' % (
            (status, body), fields)
    if not wait_console(out, re.compile(NOW_503_LINE, re.M), 5):
        return 'no log line for /now\'s 503 on the console'
    print('hello_qemu: GET /now 503 before the lease, with the RTC\'s %s refused' % date)
    start_dhcp()
    # The client's DISCOVERs back off while no server answers (RFC 2131 4.1): the next may
    # be half a minute away.
    lease = wait_console(out, LEASE_LINE, 35)
    if not lease:
        return 'no lease once the DHCP server started'
    synced = time.monotonic()
    problem = check_time(lease.group(1), None, HOST_ADDR)
    if problem is None:
        print('hello_qemu: the clock set %.1f s after the lease' % (time.monotonic() - synced))
    return problem


class NoServer:
    """In dnsmasq's place until --now-before-lease starts it: nothing to stop, no log."""

    def stop(self):
        pass

    def read_log(self):
        return ''


def check_dns6_only(addr, dnsmasq_log):
    """--dns6-only's checks: the lease named no DNS server (dnsmasq's DHCP log sent no
    option 6), and /now's time is NTP's from HOST_ADDR6, its pool found through DHCPv6's DNS
    server alone (check_time): why not, or None."""
    if not re.search(r'DHCPACK\(tap0\)', dnsmasq_log):
        return 'no DHCPACK in dnsmasq\'s log'
    if re.search(r'option:\s+6 dns-server', dnsmasq_log):
        return 'the lease named a DNS server (dnsmasq sent option 6)'
    print('hello_qemu: the lease names no DNS server')
    synced = time.monotonic()
    problem = check_time(addr, None, HOST_ADDR6)
    if problem is None:
        print('hello_qemu: the clock set %.1f s after the routes, from %s found through '
              'DHCPv6\'s DNS server' % (time.monotonic() - synced, HOST_ADDR6))
    return problem


def check_dns4_only(addr, dnsmasq_log):
    """--dns4-only's checks: the lease named the DNS server (dnsmasq sent option 6) and
    nothing answered DHCPv6, and /now's time is NTP's from HOST_ADDR, its pool found through
    the lease's server, which the image learnt from the host's address hook alone
    (check_time): why not, or None."""
    if not re.search(r'option:\s+6 dns-server', dnsmasq_log):
        return 'the lease named no DNS server (dnsmasq sent no option 6)'
    if re.search(r'DHCP(REPLY|ADVERTISE)', dnsmasq_log):
        return 'dnsmasq answered DHCPv6 in an IPv4-only lab'
    print('hello_qemu: the lease names the only DNS server')
    synced = time.monotonic()
    problem = check_time(addr, None, HOST_ADDR)
    if problem is None:
        print('hello_qemu: the clock set %.1f s after the routes, from %s found through the '
              'lease\'s DNS server' % (time.monotonic() - synced, HOST_ADDR))
    return problem


def check_dns_sd(addr, name, secure):
    """DNS-SD: NAME as `_http._tcp` on port 80, and with `secure` as `_https._tcp` on 443,
    each a PTR to the instance and its SRV naming NAME.local and the port: why not, or
    None."""
    services = [('_http._tcp', 80)] + ([('_https._tcp', 443)] if secure else [])
    for service, port in services:
        instance = '%s.%s.local.' % (name, service)
        ptr = dig_mdns(addr, service + '.local', 'PTR')
        if ptr != [instance]:
            return 'DNS-SD %s.local PTR: %r, wanted %s' % (service, ptr, instance)
        srv = dig_mdns(addr, instance, 'SRV')
        if len(srv) != 1 or srv[0].split()[2:] != [str(port), '%s.local.' % name]:
            return 'DNS-SD %s SRV: %r, wanted port %d on %s.local' % (instance, srv, port, name)
        print('hello_qemu: DNS-SD %s on port %d' % (instance, port))
    return None


def output(out):
    """What the guest has written to OUT so far, read by position (os.pread) rather than
    through the file offset the guest shares (qemu_run.output_file): the guest's O_APPEND
    write between a seek(0) and a read moves that offset to the end, and the read gave ''.
    Line ends as text mode gave them: '\\r\\n' and a lone '\\r' are '\\n'."""
    fd = out.fileno()
    data = bytearray()
    while True:
        chunk = os.pread(fd, 1 << 16, len(data))
        if not chunk:
            break
        data += chunk
    text = data.decode('utf-8', errors='replace')
    return text.replace('\r\n', '\n').replace('\r', '\n')


def check_ready_lines(console, name):
    """--mdns-conflict's last check: why CONSOLE's mDNS ready lines are not one per name
    served, NAME's (if the image served it before the lease) before NAME-2's, or None."""
    names = re.findall(r'^ready: (\S+)\.local serving', console, re.M)
    if names not in ([name + '-2'], [name, name + '-2']):
        return 'ready lines by %r, wanted one per name served, ending with %s-2' % (names, name)
    print('hello_qemu: ready lines by %s' % ', '.join(names))
    return None


# The boot line of the image's limits (platforms/web-host/uefi/src/host.cpp, print_limits:
# change both): hello.cpp passes no web::connection_limit, so the host's default.
LIMITS_LINE = re.compile(
    r'^limits: (\d+) connections, request head (\d+) bytes; at worst (\d+) KiB \(tables of '
    r'(\d+) TCP connections (\d+) KiB, TCP buffers (\d+) KiB, HTTP (\d+) KiB, bodies (\d+) KiB, '
    r'TLS (\d+) KiB(?:, HTTP/3 (\d+) KiB)?\) of (\d+) MiB of RAM$', re.M)


def check_limits_line(console, secure):
    """Why CONSOLE's limits line is not the default limit's (32 connections, an 8192-byte
    head) with a worst case that is its parts' sum, within the RAM present, each connection's
    pulled body counted (hello.cpp's POST /items) and TLS and HTTP/3 slots exactly when
    SECURE (HTTPS served; hello.cpp selects web::h3 with web::https), or None."""
    lines = LIMITS_LINE.findall(console)
    if len(lines) != 1:
        return 'limits lines: %d, wanted one' % len(lines)
    (connections, head, total, tcp_connections, tables, tcp_buffers, http, bodies, tls, h3,
     ram_mib) = (int(v or 0) for v in lines[0])  # no HTTP/3 part: a set without web::h3
    parts = tables + tcp_buffers + http + bodies + tls + h3
    problems = []
    if (connections, head) != (32, 8192):
        problems.append('%d connections and a %d-byte head, wanted 32 and 8192' %
                        (connections, head))
    if tcp_connections < connections:
        problems.append('%d TCP connections, under the limit' % tcp_connections)
    # Each part rounds up to a KiB on its own; so does the total.
    if not parts - 6 <= total <= parts:
        problems.append('a worst case of %d KiB from parts of %d KiB' % (total, parts))
    # Each connection's TCP buffers (128 KiB and 16 KiB), its HTTP buffers and head (28 KiB).
    if tcp_buffers != tcp_connections * 144 or http != connections * 28:
        problems.append('TCP buffers %d KiB and HTTP %d KiB, wanted %d and %d' %
                        (tcp_buffers, http, tcp_connections * 144, connections * 28))
    # A body at http's max_body (64 KiB), four times over (web_host::pulled_body_bytes).
    if bodies != connections * 256:
        problems.append('bodies %d KiB, wanted %d' % (bodies, connections * 256))
    if (tls > 0) != bool(secure):
        problems.append('TLS %d KiB with HTTPS %s' % (tls, 'on' if secure else 'off'))
    if (h3 > 0) != bool(secure):
        problems.append('HTTP/3 %d KiB with HTTPS %s' % (h3, 'on' if secure else 'off'))
    if ram_mib == 0 or total > ram_mib * 1024:
        problems.append('%d KiB at worst of %d MiB of RAM, reported as within it' %
                        (total, ram_mib))
    if 'limits: at worst more than the RAM present' in console:
        problems.append('flagged as past the RAM present')
    if problems:
        return 'limits line: ' + '; '.join(problems)
    print('hello_qemu: limits %d connections (%d TCP), head %d bytes, at worst %d KiB of %d '
          'MiB' % (connections, tcp_connections, head, total, ram_mib))
    return None


def cpu_model(arch):
    """--cpu's MODEL, else the host's CPU under KVM and the fullest one elsewhere."""
    if '--cpu' in sys.argv:
        return sys.argv[sys.argv.index('--cpu') + 1]
    return 'host' if arch == 'x86_64' else 'max'


def missing_texts(console):
    """The --expect texts that `console` does not hold."""
    wanted = [text for flag, text in zip(sys.argv, sys.argv[1:]) if flag == '--expect']
    return [text for text in wanted if text not in console]


def boot_command(image, arch, tmp, display=None):
    vars_ = os.path.join(tmp, 'vars.fd')
    shutil.copy(qemu_run.vars_template(arch), vars_)
    img = os.path.join(tmp, 'esp.img')
    shutil.copy(image, img)
    cmd = qemu_run.qemu_command(
        img, vars_, netdev='tap,id=n0,ifname=tap0,script=no,downscript=no',
        mac='02:76:74:72:00:03', arch=arch, cpu=cpu_model(arch),
        devices=(display,) if display else ())
    if display:
        cmd += ['-monitor', 'unix:%s,server=on,wait=off' % os.path.join(tmp, 'monitor')]
    return cmd


def monitor(tmp, command):
    """Runs COMMAND on QEMU's monitor (its socket in TMP), waiting for the next prompt."""
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(20)
        s.connect(os.path.join(tmp, 'monitor'))
        seen = b''
        while b'(qemu) ' not in seen:
            seen += s.recv(4096)
        s.sendall(command.encode() + b'\n')
        seen = b''
        while b'(qemu) ' not in seen:
            seen += s.recv(4096)


def save_screen(ppm, target):
    """Keeps the screendump at TARGET as a PNG, and zoomed twice beside it (-x2.png)."""
    st = qemu_run.screen_text_module()
    w, h, rgb = st.read_ppm(ppm)
    st.write_png(target, w, h, rgb)
    zoomed = os.path.splitext(target)[0] + '-x2.png'
    st.write_png(zoomed, w, h, rgb, 2)
    print('hello_qemu: screendump saved as %s and %s' % (target, zoomed))


def check_screen(out, tmp, image, display, save, wanted):
    """With the console quiet, the log's lines `wanted` (regular expressions, or functions of
    the console's text returning why not) are on it and the screendump is their grid: why
    not, or None."""
    st = qemu_run.screen_text_module()
    ppm = os.path.join(tmp, 'screen.ppm')
    seen = output(out)
    for _ in range(5):
        # Past the drain's last line and a status refresh: the paint task reads the status
        # line once per text_grid::status_period (1 s, log_sink.hpp), so a step just before
        # the quiet shows only at the next refresh. Quiet for the whole wait, not only
        # during the screendump: the display draws a line after the console has printed
        # it (the drain writes the sinks in turn) and paints it up to
        # text_grid::paint_interval later, so a line that has just reached the console
        # may not be on the screen yet.
        time.sleep(1.2)
        before = output(out)
        if before != seen:
            seen = before
            continue
        monitor(tmp, 'screendump ' + ppm)
        if output(out) == before:
            break
        seen = output(out)
    else:
        return 'the console never went quiet for a screendump'
    plain = st.SGR.sub('', before)
    for want in wanted:
        if callable(want):
            problem = want(plain)
            if problem:
                return problem
        elif not re.search(want, plain, re.MULTILINE):
            return 'no log line matching %r on the console' % want
    moves = re.findall(MOVED_LINE + r'.*$', plain, re.MULTILINE)
    steps = re.findall(r' I ntp  clock stepped by .*$', plain, re.MULTILINE)
    if '--no-rtc' in sys.argv:
        # No time to move from: a first step from where the clock's own scale starts.
        if moves or not steps or SMALL_STEP.search(steps[0]):
            return 'not one large step to NTP\'s time first: %r' % (moves + steps)
        steps = steps[1:]
    elif len(moves) != 1 or not SMALL_MOVE.search(moves[0]):
        return 'not one move from the RTC\'s time to NTP\'s, by its error: %r' % moves
    for line in steps:
        if not SMALL_STEP.search(line):
            return 'a step that is not the RTC\'s error: %r' % line
    print('hello_qemu: the event log on the console has the %d lines wanted' % len(wanted))
    targets = [save] if save else []
    if os.environ.get('VTR_SAVE_SCREEN_DIR'):
        name = '%s_%s.png' % (os.path.splitext(os.path.basename(image))[0],
                              re.sub(r'[^A-Za-z0-9_.=-]+', '_', display))
        targets.append(os.path.join(os.environ['VTR_SAVE_SCREEN_DIR'], name))
    for target in targets:
        save_screen(ppm, target)
    # The grid's columns: text_grid's 8-pixel cells at its scale (grid.hpp's layout).
    width, height, _ = st.read_ppm(ppm)
    scale = max(1, min(width // 1280, height // 720))
    status = TimedStatus(width // (8 * scale))
    if not st.check(before, ppm, out=lambda s: print('hello_qemu: ' + s), console=True,
                    status=status):
        return status.problem or 'the screendump is not the event log the console shows'
    # After the clock was set, the console's lines show UTC, as the display's do.
    if not re.search(r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} I http ' + PEER +
                     r' GET /ntp HTTP/1\.1 200 ', plain, re.MULTILINE):
        return 'no GET /ntp line in UTC on the console after the clock was set'
    return None


def check_self_signed(addr, out, tmp, checks):
    """The certificate the image made (self_signed_check.py): the one whose fingerprint the
    console printed last (reissued for the lease), naming ADDR, and CHECKS through curl over
    HTTP/1.1 and HTTP/2 pinning the printed key, and /cert. The ssl context trusting it, the
    certificate's PEM file and the key's pin, or a RuntimeError."""
    deadline = time.monotonic() + 10
    while True:
        seen = self_signed_check.identity(output(out))
        trusted = None
        if seen:
            trusted = self_signed_check.trust(addr, 443, seen[0], tmp)
            if not isinstance(trusted, str):
                break
        if time.monotonic() > deadline:
            raise RuntimeError(trusted or 'no certificate lines on the console')
        time.sleep(0.5)  # the reissue for the lease may not have been printed yet
    fingerprint, pin = seen
    pem, tls = trusted
    print('hello_qemu: the served certificate is the one printed, %s' % fingerprint)
    problem = self_signed_check.check_curl(addr, 443, checks, pem, pin,
                                           lambda s: print('hello_qemu: ' + s))
    if problem is None:
        problem = self_signed_check.check_cert_route(fingerprint, pin,
                                                     lambda path: get(addr, path, tls))
    if problem is None:
        problem = self_signed_check.check_post(addr, 443, pem, pin,
                                               lambda s: print('hello_qemu: ' + s),
                                               lambda path: get(addr, path, None))
    if problem:
        raise RuntimeError(problem)
    return tls, pem, pin


# The pools the UEFI host lists for /metrics' memory gauges (decision 0116 amendment A3;
# uefi_services.hpp's list_pools and the parts': the HTTPS part's with web::h3 its
# datagrams'). hello.cpp's table fetches nothing.
MEMORY_POOLS = ['conn', 'resp', 'rx', 'tx', 'reasm', 'dhcp', 'tcp rx', 'tcp tx',
                'h3 datagrams', 'ntp dns', 'ntp', 'mdns', 'dhcp6']


def check_memory(addr):
    """After the run's requests and 3 s idle, /metrics' memory gauges (amendment A3): the
    page heap's pages held, the executor core's chunks, each listed pool in order with
    its buffers' size and strides, none unlisted and the request arenas back to at most
    their spare; each pool is printed. A problem, or None."""
    time.sleep(3)  # the connections' slots and buffers go back (the orphan drain is 2 s)
    got = _get(addr, '/metrics', None, {'Accept': 'application/json'})
    try:
        memory = json.loads(got[1])['memory'] if got[0] == 200 else None
    except (ValueError, KeyError):
        memory = None
    if memory is None:
        return 'GET /metrics at idle: no memory object: %r' % ((got[0], got[1][-300:]),)
    heap = memory['page_heap']
    if heap['held'] == 0 or heap['held'] + heap['free'] > heap['taken']:
        return '/metrics at idle: page heap %r' % heap
    if memory['default_pool']['chunks'] == 0:
        return '/metrics at idle: no default pool chunk held: %r' % memory['default_pool']
    names = [p['name'] for p in memory['pools']]
    if names != MEMORY_POOLS or memory['pools_unlisted'] != 0:
        return '/metrics at idle: pools %r (%d unlisted), wanted %r' % (
            names, memory['pools_unlisted'], MEMORY_POOLS)
    for p in memory['pools']:
        if p['leased'] > p['buffers'] or p['bytes'] < p['buffers'] * p['buffer_bytes']:
            return '/metrics at idle: pool %r' % p
    arenas = memory['arenas']
    if arenas['runs'] != 0 or arenas['pages'] > 1 or arenas['peak_held'] == 0:
        return '/metrics at idle: arenas %r' % arenas
    print('hello_qemu: memory at idle: page heap %d pages of %d B taken, %d held, %d free; '
          'default pool %d chunks, %d given back; arenas %r' % (
              heap['taken'], heap['page_bytes'], heap['held'], heap['free'],
              memory['default_pool']['chunks'], memory['default_pool']['given_back'], arenas))
    for p in memory['pools']:
        print('hello_qemu: memory at idle: pool %s: %d B buffers, %d held (%d B), %d leased, '
              '%d refused' % (p['name'], p['buffer_bytes'], p['buffers'], p['bytes'],
                              p['leased'], p['failures']))
    return None


def main():
    image = sys.argv[1]
    arch = sys.argv[sys.argv.index('--arch') + 1] if '--arch' in sys.argv else 'x86_64'
    tls = None
    secure = '--https' in sys.argv
    h3 = secure and '--h3' in sys.argv
    mdns = sys.argv[sys.argv.index('--mdns') + 1] if '--mdns' in sys.argv else None
    display = sys.argv[sys.argv.index('--display') + 1] if '--display' in sys.argv else None
    save = sys.argv[sys.argv.index('--save-screen') + 1] if '--save-screen' in sys.argv else None
    ipv6 = '--ipv6' in sys.argv
    dns6_late = ipv6 and '--dns6-late' in sys.argv
    dns6_only = ipv6 and ('--dns6-only' in sys.argv or dns6_late)
    dns4_only = not ipv6 and '--dns4-only' in sys.argv
    error_page = '--error-page' in sys.argv
    memory = '--memory' in sys.argv
    early = (sys.argv[sys.argv.index('--now-before-lease') + 1]
             if '--now-before-lease' in sys.argv else None)
    conflict = mdns is not None and secure and '--mdns-conflict' in sys.argv
    # The name the image ends up answering for: NAME-2 when the rival holds NAME (RFC 6762 9).
    # A ready line comes at the first serving state, by NAME while the image has only its
    # IPv6 link-local address, and a fresh one when the rename to NAME-2 is served: step 1
    # waits for that one.
    served = mdns + '-2' if conflict else mdns
    ready_line = re.compile(MDNS_READY % re.escape(served)) if mdns else READY
    source = HOST_ADDR6 if ipv6 else HOST_ADDR
    wanted = [line % {'source': re.escape(source)} for line in LOG_LINES]
    if '--no-rtc' in sys.argv:
        why = sys.argv[sys.argv.index('--no-rtc') + 1]
        wanted[wanted.index(RTC_LINE)] = NO_RTC_LINE % re.escape(why)
    wanted += (MDNS_LOG_LINES if mdns else []) + (IPV6_LOG_LINES if ipv6 else [])
    wanted += HTTPS_LOG_LINES if secure else []
    if not ntp_peer.available():
        print('SKIP: chronyd not installed')
        sys.exit(77)
    curl_h3 = h3_fetch.curl_h3() if h3 else None
    # Without that curl every other check still runs; the test exits 77 at the end, as
    # hello_linux_test.py does, so a skip is never a pass.
    skipped = []
    if h3 and curl_h3 is None:
        skipped.append('curl with HTTP/3 is not built (tools/interop/fetch-curl-h3.sh, '
                       'decision 0222)')
    netns.reexec_in_netns(mount=True)
    netns.setup_tap('tap0', HOST_ADDR + '/24')
    six = []
    if ipv6:
        # nodad: the address is usable at once (no other node on the link can hold it).
        netns.sh('ip', '-6', 'addr', 'add', HOST_ADDR6 + '/64', 'dev', 'tap0', 'nodad')
        # RAs for SLAAC with the Other flag, stateless DHCPv6 naming the host's DNS server
        # (RFC 4861, 4862, 8415 18.3.6), and pool.ntp.org's AAAA record.
        six = ['--enable-ra', '--dhcp-range=::,constructor:tap0,ra-stateless,64,10m',
               '--dhcp-option=option6:dns-server,[%s]' % HOST_ADDR6,
               '--address=/pool.ntp.org/' + HOST_ADDR6]
    ntp_peer.own_run_chrony()
    peer = ntp_peer.Chronyd(HOST_ADDR, '192.168.100.0/24', *(
        (HOST_ADDR6, NET6) if ipv6 else ()))
    # DHCP as the other tests have it, and DNS on the same address: pool.ntp.org is the
    # host, and nothing is forwarded. With --dns6-only the lease names no DNS server (an
    # option without a value: dnsmasq sends none).
    v4 = ['--no-resolv', '--no-hosts', '--address=/pool.ntp.org/' + HOST_ADDR,
          '--dhcp-option=option:dns-server' + ('' if dns6_only else ',' + HOST_ADDR),
          '--log-queries']
    # With --dns6-late, no RA or DHCPv6 until the image serves its routes (dns6_late below).
    # With --now-before-lease, none until /now has answered 503 (check_before_lease).
    dns = NoServer() if early else netns.Dnsmasq('tap0', dns_port=53,
                                                 extra=v4 + ([] if dns6_late else six))
    tmp = tempfile.mkdtemp(prefix='vtr-hello-')
    # Holding the name's A record before the image is up (mdns_rival.py says why that alone).
    rival = mdns_rival.Rival('tap0', mdns, HOST_ADDR) if conflict else None
    out = qemu_run.output_file()
    command = boot_command(image, arch, tmp, display)
    if early:
        command += ['-rtc', 'base=%s' % early]  # an RTC the clock refuses as implausible
    guest = subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT)
    started = time.monotonic()
    problem = None
    try:
        deadline = started + (60 if arch == 'x86_64' else 180)
        ready = None
        while time.monotonic() < deadline and guest.poll() is None:
            ready = ready_line.search(output(out))
            if ready:
                break
            time.sleep(0.2)
        if not ready:
            raise RuntimeError('no ready line on the console')
        absent = missing_texts(output(out))
        if absent:
            raise RuntimeError('not on the console: %r' % absent)
        if early:
            def start_dhcp():
                nonlocal dns
                # --no-ping: the offer at once, not after dnsmasq's 3 s address check, so
                # the client's next DISCOVER, already backed off, is answered at once.
                dns = netns.Dnsmasq('tap0', dns_port=53, extra=v4 + ['--no-ping'])
            raise Finished(check_before_lease(out, early, start_dhcp))
        if mdns:
            # Found by name: a multicast query, confirmed by dig sent to the responder.
            boot_ms = int(ready.group(1))
            addr = netns.resolve(served, time.time() + 20)
            if not addr.startswith('192.168.100.') or addr == HOST_ADDR:
                raise RuntimeError('%s.local resolved to %s, not the lease' % (served, addr))
            print('hello_qemu: %s.local resolves to %s' % (served, addr))
        else:
            addr, boot_ms = ready.group(1), int(ready.group(2))
        print('hello_qemu: ready at %s, %d ms since power-on (%.1f s after QEMU started)' %
              (addr, boot_ms, time.monotonic() - started))
        limits_problem = check_limits_line(output(out), '--image-https' in sys.argv)
        if limits_problem:
            raise RuntimeError(limits_problem)
        if conflict:
            raise Finished(mdns_rival.check_renamed(
                mdns, addr, 443, lambda: output(out), tmp, rival, addr,
                lambda s: print('hello_qemu: ' + s)) or check_ready_lines(output(out), mdns))
        checks = [('/', 200, 'Hello from vtr!\n'), ('/items/1', 200, '{"id":1,"name":"serve"}'),
                  ('/items/9', 404, None)]
        if mdns:
            sd_problem = check_dns_sd(addr, mdns, secure)
            if sd_problem:
                raise RuntimeError(sd_problem)
        if secure:
            if ipv6:
                wait_reissued(out)
            tls, pem, pin = check_self_signed(addr, out, tmp, checks)
            if h3:
                announced = (get(addr, '/', None, ('Alt-Svc',))[2]['Alt-Svc'],
                             get(addr, '/', tls, ('Alt-Svc',))[2]['Alt-Svc'])
                # With --ipv6, HTTP/3 at the SLAAC address too, on the one dual-stack socket
                # (decision 0108 items 14 and 29), and the same Alt-Svc on IPv6 TCP.
                hosts = [addr]
                if ipv6:
                    slaac = slaac_line(out).group(1)
                    announced6 = (get(slaac, '/', None, ('Alt-Svc',))[2]['Alt-Svc'],
                                  get(slaac, '/', tls, ('Alt-Svc',))[2]['Alt-Svc'])
                    if announced6 != announced:
                        raise RuntimeError('Alt-Svc over IPv6 TCP %r, over IPv4 %r' % (
                            announced6, announced))
                    print('hello_qemu: Alt-Svc over IPv6 TCP as over IPv4')
                    hosts.append(slaac)
                h3_problem = h3_fetch.check_host(hosts, 443, checks, pem, pin, announced,
                                                 lambda s: print('hello_qemu: ' + s))
                if h3_problem is None and curl_h3:  # curl, on hello-web's HTTP/3 (0222)
                    h3_problem = h3_fetch.check_curl(curl_h3, hosts, 443, checks, pem, pin,
                                                     lambda s: print('hello_qemu: ' + s),
                                                     tempfile.mkdtemp(prefix='vtr-hello-'))
                if h3_problem:
                    raise RuntimeError(h3_problem)
        schemes = [None] if tls is None else [None, tls]
        for scheme in schemes:
            name = 'https' if scheme else 'http'
            for path, status, body in checks:
                got = get(addr, path, scheme)
                if got[0] != status or (body is not None and got[1] != body):
                    raise RuntimeError('GET %s (%s): %r, wanted %r %r' %
                                       (path, name, got, status, body))
                print('hello_qemu: GET %s %d (%s)' % (path, status, name))
        if dns6_late:
            # The lease is bound and the IPv4 hook has run: now RAs and DHCPv6 start, so
            # only the IPv6 hook can tell the image that a DNS server has come.
            log = dns.read_log()
            dns.stop()
            dns = netns.Dnsmasq('tap0', dns_port=53, extra=v4 + six)
            if re.search(r'DHCP(REPLY|ADVERTISE)|RTR-ADVERT', log):
                raise RuntimeError('dnsmasq sent an RA or answered DHCPv6 before the routes')
            print('hello_qemu: RAs and DHCPv6 start after the routes')
            late_problem = check_announced_late(out)
            if late_problem:
                raise RuntimeError(late_problem)
        if dns6_only:
            raise Finished(check_dns6_only(addr, log + dns.read_log() if dns6_late else
                                           dns.read_log()))
        if dns4_only:
            raise Finished(check_dns4_only(addr, dns.read_log()))
        fail_problem = check_fail(addr, error_page)
        if fail_problem:
            raise RuntimeError(fail_problem)
        synced = time.monotonic()
        for scheme in schemes:
            time_problem = check_time(addr, scheme, source) or check_dashboard(addr, scheme)
            if time_problem:
                raise RuntimeError(time_problem)
        print('hello_qemu: the clock set %.1f s after the routes' % (time.monotonic() - synced))
        # After /now's 503: these take seconds, in which the clock would be set.
        if ipv6:
            six_problem = check_ipv6(out, mdns, addr, secure, tmp)
            if six_problem:
                raise RuntimeError(six_problem)
        peer.stop()
        dns.stop()
        got = get(addr, '/now')
        # offset_s is what the last adjustment left, never the step off the RTC's seed
        # (decision 0108 amendment A5), as in the synchronized check above.
        late = ntp_peer.time_problem(got[1]) if got[0] == 200 else 'GET /now: %r' % (got,)
        if late:
            raise RuntimeError('with the NTP server and DNS gone: ' + late)
        print('hello_qemu: GET /now 200 with the NTP server and DNS gone (holdover)')
        # One ready line, by the name: no rename, and any probe after the first serving state
        # (an address that came after it) names the same name.
        ready_names = re.findall(r'^ready: (\S+)\.local serving', output(out), re.M)
        if mdns and ready_names != [mdns]:
            raise RuntimeError('ready lines by %r, wanted one, by %s' % (ready_names, mdns))
        if display:
            if not UNSYNCED_SEEN:
                wanted.remove(NOW_503_LINE)
            if 'http' not in RTC_SEEN and 'https' not in RTC_SEEN:
                wanted.remove(NOW_RTC_LINE)
                print('hello_qemu: the clock was set before the first GET /now (no RTC line)')
            screen_problem = check_screen(out, tmp, image, display, save, wanted)
            if screen_problem:
                raise RuntimeError(screen_problem)
        if memory:
            memory_problem = check_memory(addr)
            if memory_problem:
                raise RuntimeError(memory_problem)
    except Finished as e:
        problem = e.problem
    except RuntimeError as e:
        problem = str(e)
    finally:
        guest.kill()
        guest.wait()
        if rival:
            rival.stop()
        dns.stop()
        peer.stop()
    if problem:
        # The whole console: a failure's cause may be at boot, long before its last lines.
        sys.stdout.write(output(out))
        sys.stdout.write(dns.read_log()[-2000:])
        sys.exit('hello_qemu FAILED: ' + problem)
    if skipped:
        print('SKIP: every other check passed; not run: ' + '; '.join(skipped))
        sys.exit(77)
    print('hello_qemu ok: %s, %.1f s' % (arch, time.monotonic() - started))


if __name__ == '__main__':
    main()
