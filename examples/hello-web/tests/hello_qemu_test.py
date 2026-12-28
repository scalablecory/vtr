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
   for its level, its data a console line); the console shows no ring drop and no
   request's "acked at" record (the peer's acknowledgment of its response's last byte),
   which /log's events carry;
3. chronyd and dnsmasq stopped: GET /now is still NTP's time (the clock's holdover).

With --memory (hello_web_qemu), after step 3 and 3 s idle GET /metrics' memory gauges
(decision 0116 amendment A3): the page heap's pages held, the default pool's chunks, every
host and service pool listed in order with its buffers held, and the request arenas back
to their spare, are checked and printed; with a zoned display the same document's display
object (its paint task's frames, longest and mean frame) too, printed once with the frame
rate, and without one no such object.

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

With --ipv6-code instead (hello_web_qemu_ipv6_code, with --ipv6 and --display), dnsmasq
ignores DHCPv4, so the image holds no lease: once the console shows its SLAAC address and the
169.254/16 address web::link_local binds, the display's scan code reads back from a
screendump as `http://[` and the SLAAC address `]/`, not the link-local IPv4 address the
status bar shows; the rest is not run.

With --mdns-conflict too (hello_web_qemu_mdns_conflict, with --mdns NAME and --https, an IPv4-only
lab), another responder on tap0 holds NAME.local's A record before the image boots (mdns_rival.py,
from HOST_ADDR), so the image's responder takes NAME-2 once it has the lease: step 1 waits for the
fresh ready line by NAME-2 (after the one by NAME, if the image served it from its IPv6 link-local
address first), finds the address by resolving NAME-2.local, and checks what hello_web_twin's
conflict case does (mdns_rival.check_renamed: the leaf reissued for NAME-2.local, verified by that
name, the old name refused) and that the console has one ready line per name served; the rest is not
run. Without it, an --mdns run ends by checking that the console has one ready line, by NAME.

With --error-page (hello_web_qemu: hello.cpp passes web::error_page), /fail and
/fail/plain are the error page; without it a bare 500. With --async-frames (an image built with
VTR_ASYNC_FRAMES) /fail's coroutine is shown waiting at its await of ship, with that line.

With --display DEVICE (hello_web_qemu: hello.cpp passes web::event_log), QEMU has that display
device (q35's `VGA,xres=W,yres=H`, AArch64's `ramfb`), and at the end, with the console quiet: the
event log's lines are on the console (the lease, each request, the NTP pool's lookup, the source
added, the time from the RTC stamped with that time marked `~HH:MM:SS.cc`, and one move from it to
NTP's, under 3 s), and QEMU's screendump (through its monitor) is the text grid those coloured
console lines draw (tools/test-runner/screen_text.py's console replay), pixel for pixel, its status
line read back and matched to STATUS_LINE (the clock's offset under a second shown, not "ntp not
synchronized"). With web::zoned_display (the console's `display: WxH, zoned, ...` line) the
screendump is read back instead (screen_text.read_zones): the status bar (its counts with the core's
busy share, ZONED_COUNTS), the requests' lines ended with a check; then GET /log held open is a live
line, and once closed the same line ends with a check. --save-screen PNG (or $VTR_SAVE_SCREEN_DIR)
keeps the screendump, and a copy zoomed twice beside it.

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
                          [--dns6-only | --dns6-late | --dns4-only | --ipv6-code]
                          [--mdns-conflict]
                          [--error-page] [--image-https (image selects TLS, independent of probes)]
                          [--display DEVICE] [--save-screen PNG]
                          [--cpu MODEL]   (QEMU's)
                          [--expect TEXT]...   (each on the console once the image is ready)
                          [--rtc none:WHY]   (the machine takes the time from its host, not
                          the RTC, and has none for that reason: the log says so, /now never
                          gives a time before NTP's, whose first step is years)
                          [--rtc DATE]   (QEMU's RTC at DATE, which the clock refuses, and no
                          DHCP server until /now has answered 503 at the link-local address;
                          with --display, the screendump then the grid the console draws,
                          the 503's line on it and the status line with no address or time,
                          and the lease's row waiting for an offer with its time left;
                          then dnsmasq, started DHCP_LEAD_S before the client's next
                          DISCOVER, read from tap0 (dhcp_watch.py), pinging the address it
                          offers (the OFFER 3 s late, after the image's 169.254/16 address
                          is bound), the lease within LEASE_AFTER_DHCP_S, its REQUEST from
                          0.0.0.0, and NTP's time: nothing else)
                          [--keep-console FILE]   (the console goes to FILE as it comes, and
                          stays; without, it is a file in the lab's directory, whose path is
                          printed at the start and which stays unless the test passes)
The options from --cpu on are hello_lab.py's, which the other tests of its lab take too.
"""
import http.client
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hello_lab  # noqa: E402  (first: it finds the tools' modules)
import dhcp_watch  # noqa: E402
import log_lines  # noqa: E402
import netns  # noqa: E402
import mdns_rival  # noqa: E402
import ntp_peer  # noqa: E402
import qemu_run  # noqa: E402
import self_signed_check  # noqa: E402
import h3_fetch  # noqa: E402
from hello_lab import HOST_ADDR, HOST_ADDR6, output, wait_console  # noqa: E402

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
# The zoned display's status bar: STATUS_LINE without the requests' count, which the zoned
# host takes out (zoned_screen::without_requests in
# platforms/web-host/uefi/include/vtr/web_host/host_zoned_display.hpp: change both), as the
# bar's own "M served" counts them. A line wider than the bar ends in an ellipsis
# (AArch64's 800 pixels): it is checked through its UTC, and what follows must begin the
# NTP part.
ZONED_STATUS_LINE = re.compile(STATUS_LINE.pattern.replace(r'UTC  requests (\d+)  ', 'UTC  '))
ZONED_STATUS_HEAD = re.compile(
    r'vtr  192\.168\.100\.\d+  (?P<utc>[0-2]\d:[0-5]\d:[0-5]\d) UTC(?P<rest>.*)…$')
# The zoned status bar's right part (canvas's zoned_draw.cpp, draw_status: change both): the
# operations in flight, the core's busy share (the host times its run loop's idle waits,
# platforms/web-host/common/include/vtr/web_host/busy_meter.hpp; a whole percentage), the
# requests served.
ZONED_COUNTS = re.compile(r'\d+ in flight   (?P<busy>\d{1,3})% busy   \d+ served$')
# The console's notice of records its queue refused (vtr/log/queued.hpp's queued_drop_site).
CONSOLE_DROPPED = re.compile(r' W log  dropped (\d+) records: this sink fell behind$', re.M)
# The columns of " from SERVER" (either server the line may name: both are as long).
STATUS_SERVER_COLUMNS = len(' from 192.168.100.1')
# How far the status line's UTC may be behind the host's when read: the paint task's status
# period (1 s), the console's quiet wait and the screendump.
STATUS_BEHIND_S = 15


class TimedStatus:
    """STATUS_LINE whose UTC is the host's (chronyd serves the host's clock), at most
    STATUS_BEHIND_S behind it, naming its server wherever the display's `columns` hold it:
    what screen_text.check matches the status line with; with ZONED, the zoned bar's
    (ZONED_STATUS_LINE, or a line it cut: ZONED_STATUS_HEAD)."""

    def __init__(self, columns, zoned=False):
        self.problem = None
        self.columns = columns
        self.whole = ZONED_STATUS_LINE if zoned else STATUS_LINE
        self.pattern = self.whole.pattern

    def match(self, text):
        found = self.whole.match(text)
        if not found and self.whole is ZONED_STATUS_LINE:
            found = ZONED_STATUS_HEAD.match(text)
            rest = found.group('rest') if found else None
            if rest is None or not ('  ntp'.startswith(rest) or rest.startswith('  ntp')):
                return None
            whole = False
        elif not found:
            return None
        else:
            whole = True
        if whole and not found.group('server') and \
                len(text) + STATUS_SERVER_COLUMNS <= self.columns:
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
# A request made over plain HTTP and over HTTPS, whose line says TLS: one of the two is enough,
# since a burst of requests may drop lines of the console ("dropped N records").
EITHER = r' HTTP/1\.1(?: TLS)? '
NOW_503_LINE = r' W http ' + PEER + r' GET /now' + EITHER + '503 '  # when the run saw a 503
# When the run saw /now answer with the RTC's time: that request's line, stamped with it
# (log::write_approximate_timestamp: `~HH:MM:SS.cc`).
NOW_RTC_LINE = (r'^~[0-2]\d:[0-5]\d:[0-5]\d\.\d\d I http ' + PEER +
                r' GET /now' + EITHER + '200 ')
# The RTC's time, the line stamped with it (marked), until NTP's; and with --rtc none:WHY.
RTC_LINE = (r'^~[0-2]\d:[0-5]\d:[0-5]\d\.\d\d I ntp  time from the RTC: '
            r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ, not synchronized$')
NO_RTC_LINE = r' W ntp  no time from the host \(%s\): no time until NTP\'s$'
# An operation's time, after its end's undecorated line (log_lines.py).
TOOK = ' ' + log_lines.ELAPSED + '$'
# The event log's lines the run must have put on the console (SGR codes removed,
# undecorated); the pool's source is HOST_ADDR, or with --ipv6 HOST_ADDR6 (its AAAA record
# asked first). The lease's line ends its exchange, the pool's its lookup.
LOG_LINES = [
    r' I dhcp address 192\.168\.100\.\d+, DNS server 192\.168\.100\.1' + TOOK,
    r' I http ' + PEER + r' GET /' + EITHER + '200 ',
    r' N http ' + PEER + r' GET /items/9' + EITHER + '404 ',
    r' E http ' + PEER + r' GET /fail HTTP/1\.1 threw: 500 ',
    r' I dns  (?:AAAA|A) pool\.ntp\.org → %(source)s' + TOOK,
    r' I ntp  %(source)s added from the pool$',
    RTC_LINE,
    NOW_503_LINE,
    NOW_RTC_LINE,
    r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} I http ' + PEER + r' GET /now' + EITHER + '200 ',
    r' I http ' + PEER + r' GET /ntp' + EITHER + '200 ',
]
# With --mdns, the responder's claim of the name (an operation: its start, its steps, its
# end), and the set it advertises with the lease's address added (A first, so it is the
# set's first line) as the cause of a claim; with --ipv6, the addresses and DHCPv6's DNS
# server, and the sets in full with the ULA SLAAC address added (address_sets).
MDNS_LOG_LINES = [r' I mdns vtr\.local advertises 192\.168\.100\.\d+ \(1 of \d+, added\)\n'
                  r'(?:[^\n]* [IW] mdns vtr\.local (?:no longer )?advertises [^\n]*\n)*'
                  r'[^\n]* I mdns > claim vtr\.local$',
                  r' I mdns ~ probe 3 of 3$', r' I mdns ~ announcing$',
                  r' I mdns vtr\.local serving' + TOOK]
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
# With --https, a handshake for each version curl and Python asked for, curl's HTTP/2
# requests named as such, and its HTTP/1.1 POST, made over TLS alone.
HTTPS_LOG_LINES = [r' I tls  handshake, ALPN h2' + TOOK,
                   r' I tls  handshake, ALPN http/1\.1' + TOOK,
                   r' I http ' + PEER + r' GET /items/1 HTTP/2 200 ',
                   r' N http ' + PEER + r' GET /items/9 HTTP/2 404 ',
                   r' I http ' + PEER + r' POST /items HTTP/2 201 ',
                   r' I http ' + PEER + r' POST /items HTTP/1\.1 TLS 201 ']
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


def check_time(addr, tls, source, rtc=True):
    """GET /now until the image's NTP clock is set (the RTC's time without Date until then,
    or 503 with Retry-After with none, always so without RTC), then NTP's time with Date,
    and /ntp, whose source is `source` (an address): why it is wrong, or None."""
    shown = ('[%s]:123' if ':' in source else '%s:123') % source
    name = 'https' if tls else 'http'
    deadline = time.monotonic() + 30
    while True:
        status, body, fields = get(addr, '/now', tls, ('Retry-After', 'Date'))
        quality = ntp_peer.now_quality(body) if status == 200 else None
        if status == 200 and quality is not None and quality.startswith('synchronized stratum '):
            break
        if status == 200:
            if not rtc:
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
# wraps it in its own order_failed (std::throw_with_nested), shown first, thrown while the
# failure, the root cause, was handled (decision 0107 item 8); /fail/plain throws the
# application's own exception; each exception has the calls that led to it, named with the
# type from the image's embedded table (decision 0107 item 10), and the page the image line
# tools/symbolize/symbolize.py reads.
PAGE_PARTS = {
    '/fail': ('<title>500 Internal Server Error</title>',
              '<h1>the order could not ship</h1>\n<p><b>order_failed</b> <i>thrown from</i> '
              '<b>fail(...)</b> at <b>hello.cpp:',
              '<section><p>It was thrown while handling this, the root cause:</p>\n'
              '<h2>out of range</h2>\n<p><b>vtr::state_conflict</b> <i>thrown from</i> '
              '<b>take(...)</b> at <b>hello.cpp:',
              'exception: order_failed\nwhat: the order could not ship\nthrown from: fail(...) ',
              'thrown while handling this, the root cause:\nexception: vtr::state_conflict\n'
              'what: out of range\ncode: out of range\nthrown from: take(...) at hello.cpp:',
              "calls, the latest first (*: the application's own code):\n  #0 0x"),
    '/fail/plain': ('<title>500 Internal Server Error</title>',
                    '<h1>&lt;oops&gt; &amp; &quot;why&quot;</h1>\n<p><b>oops</b> ',
                    'exception: oops\nwhat: &lt;oops&gt; &amp; &quot;why&quot;\n',
                    "calls, the latest first (*: the application's own code):\n  #0 * 0x"),
}
# Each page's image line, and the frames that name the route's functions, each classed by
# the image's table (decision 0107 item 10a). First the layout: the application's calls
# shaded, each with its place and its source line, take() and the coroutine ship's that
# called it, then the coroutine that awaits them. Then the text behind it, the application's
# starred. /fail's order_failed left fail's coroutine: its awaited frames are fail's (the
# application's), then the router's through to the detached task that runs the connection
# (the platform's), and its cause follows. The cause, a raise, is vtr::raise's own frame
# first (the platform's), then take()'s and ship's (the table names them by their arguments
# elided); after the machine frames, the coroutine it left first, ship's, then one line for
# those the trace above holds too (examples/hello-web/sim/twin_test.cpp, fail_layout to
# fail_awaited, and hello_linux_test.py's FAIL_PAGES: change all three). The plain throw's
# first frame is fail_plain()'s, the application's.
PAGE_IMAGE = re.compile(r'^image: build [0-9a-f]{40} at 0x[0-9a-f]{16}$', re.M)
SHADED = (r'<div class="app"><b>%s\(\.\.\.\)</b> at <b>hello\.cpp:\d+</b>'
          r'<code>%s</code></div>\n')
CALLED = r'^  #%s \* 0x[0-9a-f]+ %s at hello\.cpp:\d+\n       %s$'
AWAITED = r'^  #\d+ \* 0x[0-9a-f]+ %s\(\.\.\.\), which begins at hello\.cpp:\d+ \(awaited\)\n'
RAISED = r'vtr::raise&lt;vtr::state_conflict&gt;\(vtr::errc::out_of_range\);'


def page_named(async_frames):
    """The lines that name each failing route's functions, for an image built with VTR_ASYNC_FRAMES
    or not (`async_frames`, --async-frames). With it, fail's coroutine waits at its await of ship,
    whose line it shows in the layout and after ship's in the text; without it, the place fail
    begins at."""
    if async_frames:
        waits = (r'<div class="app"><b>fail\(\.\.\.\)</b>, waiting at <b>hello\.cpp:\d+</b>'
                 r'<code>co_await ship\(db\);</code></div>\n')
        waits_text = (r'  #\d+ \* 0x[0-9a-f]+ fail\(\.\.\.\), waiting at hello\.cpp:\d+ '
                      r'\(awaited\)\n       co_await ship\(db\);\n')
    else:
        waits = (r'<div class="app"><b>fail\(\.\.\.\)</b>, which begins at '
                 r'<b>hello\.cpp:\d+</b></div>\n')
        waits_text = ''
    return {
        '/fail': (re.compile(SHADED % ('take', RAISED) + SHADED % ('ship', r'take\(db, 9\);') +
                             r'<p class="by">awaited by</p>\n' + waits +
                             r'<details><summary>[1-9]\d* platform '),
                  re.compile(r'^  #0 0x[0-9a-f]+ vtr::raise&lt;\.\.\.&gt;'
                             r'\(\.\.\.\)\+0x[0-9a-f]+$', re.M),
                  re.compile(CALLED % ('1', r'take\(\.\.\.\)', RAISED), re.M),
                  re.compile(CALLED % ('2', r'ship\(\.\.\.\)', r'take\(db, 9\);'), re.M),
                  re.compile(AWAITED % 'fail' +
                             r'  #\d+ 0x[0-9a-f]+ vtr::web::router&lt;\.\.\.&gt;'
                             r'::pull_body&lt;\.\.\.&gt;\(\.\.\.\) \(awaited\)\n'
                             r'(?:  #\d+ 0x[0-9a-f]+ \S.* \(awaited\)\n)*'
                             r'  #\d+ 0x[0-9a-f]+ vtr::detail::run_detached\(\.\.\.\) '
                             r'\(awaited\)\n'
                             r'\nthrown while handling this, the root cause:\n', re.M),
                  re.compile(AWAITED % 'ship' + waits_text +
                             r'  \(from here the same [1-9]\d* coroutines as above\)$', re.M)),
        '/fail/plain': (re.compile(CALLED % ('0', r'fail_plain\(\)', r'throw oops\{\};'),
                                   re.M),),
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
    if got[0] != 200 or "new EventSource('/log?you='+you)" not in got[1] or \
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


def log_connection(addr, tls):
    """A connection for GET /log: plain on port 80, or over TLS (an SSLContext) on 443."""
    if tls is None:
        return http.client.HTTPConnection(addr, 80, timeout=20)
    c = http.client.HTTPSConnection(addr, 443, timeout=20, context=tls)
    raw = socket.create_connection((addr, 443), timeout=20)
    c.sock = tls.wrap_socket(raw, server_hostname=addr)
    return c


def read_log(addr, tls, count):
    """The first `count` events of GET /log (text/event-stream, chunked), as (name, data)
    pairs, the stream then closed by this side; or why not. Their ids must count up by
    one from the first."""
    c = log_connection(addr, tls)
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


# The logger's warning that its ring dropped records (log::drop_site): those records are
# lost to every sink, the display and the live feed as well as the console. The console's
# own drops, behind its queue (log::queued_drop_site), are another line.
RING_DROP_LINE = re.compile(r' W log  dropped \d+ records on core \d+$', re.M)


# The console is settled once it writes nothing new for SETTLED_S; it is waited for at most
# SETTLE_WAIT_S (a console that never settles goes on; the line checks then judge).
SETTLED_S = 0.5
SETTLE_WAIT_S = 10


def wait_settled(out, quiet_s, wait_s):
    """Waits until the plain console has grown by nothing for QUIET_S, at most WAIT_S: the
    console has sent its queue. Whether it settled."""
    deadline = time.monotonic() + wait_s
    size, since = len(hello_lab.plain(out)), time.monotonic()
    while time.monotonic() < deadline:
        time.sleep(0.1)
        now = len(hello_lab.plain(out))
        if now != size:
            size, since = now, time.monotonic()
        elif time.monotonic() - since >= quiet_s:
            return True
    return False


def check_ring_kept(out, what):
    """Why the console shows the logger's ring dropping records by now, or None. WHAT
    names the requests made so far."""
    found = RING_DROP_LINE.search(hello_lab.plain(out))
    if found:
        return 'the log ring dropped records during %s: %r' % (what, found.group(0).strip())
    return None


# A sent response's acknowledgment (event_log.hpp's request_acked), which the image's
# receive loop gives its event log through its input tap (host_input.hpp): an aside
# (log::site::aside), a line of /log's and none of the console's.
ACKED_LINE = re.compile(r' I http ~ #\d+ acked at \d+(\.\d{3})? [num]?s$', re.M)
# How long /log is read for an acknowledgment after the request that makes one.
ACKED_WAIT_S = 10


def check_acked(addr, tls, out):
    """Why the acknowledgments are not where they belong, or None: the console holds no
    "acked at" line after the routes, and /log's events carry one for a GET / made while
    the stream is open."""
    found = ACKED_LINE.search(hello_lab.plain(out))
    if found:
        return 'the console printed an acknowledgment: %r' % found.group(0).strip()
    c = log_connection(addr, tls)
    try:
        c.request('GET', '/log', headers={'Host': 'vtr.local', 'Accept': 'text/event-stream'})
        r = c.getresponse()
        if r.status != 200:
            return 'GET /log: %r' % r.status
        got = get(addr, '/', tls)
        if got[0] != 200:
            return 'GET / beside /log: %r' % (got,)
        deadline = time.monotonic() + ACKED_WAIT_S
        while time.monotonic() < deadline:
            line = r.readline()
            if not line:
                return 'GET /log ended before an acknowledgment'
            text = hello_lab.SGR.sub('', line.decode('utf-8', 'replace')).rstrip('\r\n')
            if text.startswith('data:') and ACKED_LINE.search(text[5:]):
                say('/log carries %r' % text[5:])
                return None
        return 'no "acked at" event on /log in %d s after GET /' % ACKED_WAIT_S
    except (OSError, http.client.HTTPException) as e:
        return 'GET /log: %s' % e
    finally:
        c.close()


def check_fail(addr, error_page, async_frames=False):
    """For /fail and /fail/plain: GET it then GET /items/0 on one connection, then GET / on
    a new one: why it is wrong, or None. With `error_page` (hello.cpp passes
    web::error_page) each is the page (PAGE_PARTS), its image line and the route's
    function named in its trace (PAGE_IMAGE, page_named(async_frames)); without it a bare
    500."""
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
            for want in (PAGE_IMAGE, *page_named(async_frames)[path]):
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
    found = wait_console(out, SLAAC_LINE, wait_s)
    if not found:
        raise RuntimeError('no SLAAC address on the console')
    return found


def wait_reissued(out):
    """Waits until the console printed the certificate reissued for the SLAAC address (its
    lines after the SLAAC line), so the certificate stays the same through the checks."""
    slaac_line(out)
    after = SLAAC_LINE.search(output(out)).end()  # its place with the colours, as read below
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
    # Undecorated (log_lines.py, as wait_console reads it): a claim's start, or its probes
    # begun again when one was open.
    late = re.compile(r' I mdns vtr\.local advertises %s \(\d+ of \d+, added\)\n'
                      r'(?:[^\n]* mdns vtr\.local (?:no longer )?advertises [^\n]*\n)*'
                      r'[^\n]* I mdns (?:> claim vtr\.local|~ probe 1 of \d+)$' %
                      re.escape(address), re.MULTILINE)
    if wait_console(out, late, LATE_ANNOUNCE_S):
        print('hello_qemu: the responder probes for %s, which came after vtr.local was '
              'served' % address)
        return None
    return ('the responder was not told of %s, which came after vtr.local was served (no '
            'address set marking it added, then probing, within %.0f s)' % (
                address, LATE_ANNOUNCE_S))


# --rtc DATE: the RTC's line for an implausible DATE (ntp_seeded's), the guest's
# link-local address (host_ipv6.hpp's console line), and the lease's line.
IMPLAUSIBLE_LINE = r' W ntp  the RTC\'s %sT[0-9:]+Z is implausible: no time until NTP\'s$'
LINK_LOCAL_LINE = re.compile(r'IPv6 address (fe80::[0-9a-f:]+) at \d+ ms since power-on')
LEASE_LINE = re.compile(r' I dhcp address (192\.168\.100\.\d+), DNS server ')
# dnsmasq starts DHCP_LEAD_S before the earliest moment the client's next DISCOVER may leave
# (dhcp_watch.next_discover, from the DISCOVERs seen on tap0; its start takes 0.3 s), so
# that DISCOVER is the one it answers.
DHCP_LEAD_S = 2.0
# How soon after dnsmasq starts the lease comes: that DISCOVER (within DHCP_LEAD_S and its
# 2 s window), dnsmasq's 3 s ping, the probe of the address before the lease's line
# (dhcp::config's RFC 5227 times: up to 1 s, three probes up to 2 s apart, 2 s for late
# answers, 7 s at most) and a margin. The REQUEST may leave once the image holds its
# 169.254/16 address: it leaves from 0.0.0.0 all the same (dhcp_watch's race), or dnsmasq's
# host would drop it.
LEASE_AFTER_DHCP_S = 18


# The status line before any address or time (format_status: no IPv4 or global IPv6
# address, the uptime, NTP not synchronized).
NO_TIME_STATUS = re.compile(
    r'vtr  no address  up \d+:[0-5]\d:[0-5]\d  requests \d+  ntp not synchronized$')


def check_screen_shows(out, tmp, line, status):
    """With the console quiet, the screendump is the grid the console's log lines draw
    (screen_text's replay, pixel for pixel), its status line matching STATUS, and a log row
    of that grid starts with a console line matching LINE (a regular expression over the
    line without its colours): why not, or None."""
    st = qemu_run.screen_text_module()
    ppm = os.path.join(tmp, 'screen.ppm')
    before = qemu_run.screendump_when_quiet(
        lambda: hello_lab.output(out), lambda: hello_lab.monitor(tmp, 'screendump ' + ppm))
    if before is None:
        return 'the console never went quiet for a screendump'
    if st.zoned_shape(before):
        # The zoned display: the 503's line ended with a cross (a 5xx fails its operation),
        # under the zoned bar's status (no requests' count: ZONED_STATUS_LINE).
        zoned = re.compile(status.pattern.replace(r'  requests \d+', '')) \
            if isinstance(status, re.Pattern) else status
        return check_zoned(st, before, ppm, zoned, r' GET /now HTTP/1\.1$', 'failed')
    # The console's queue refused records the display drew (log::queued_sink's notice): the
    # console's lines no longer replay to the screen, so comparing them proves nothing.
    dropped = sum(int(n) for n in CONSOLE_DROPPED.findall(hello_lab.SGR.sub('', before)))
    if dropped:
        return 'the console dropped %d records: the replay can\'t stand for the screen' % dropped
    if not st.check(before, ppm, out=lambda s: print('hello_qemu: ' + s), console=True,
                    status=status):
        return 'the screendump is not the event log the console shows'
    width, height, _ = st.read_ppm(ppm)
    _, columns, rows = st.layout(width, height)
    grid = st.Grid(columns, rows, st.load_font())
    st.replay_console(before, grid)
    shown = [''.join(chr(cell[0]) for cell in row) for row in grid.cells()[1:]]
    # Each row as it is and undecorated (log_lines.py: an operation's end, its time after it).
    shown += [log_lines.undecorated(text.rstrip()) for text in shown]
    if not any(re.search(line, text) for text in shown):
        return 'no row of the display matching %r' % line
    return None


# The lease's words on the display while no server answers (decision 0244 amendment A4:
# canvas's waiting_words): the wait for an offer after its state, or alone, with the time
# left to the DISCOVER's retransmission, none under a millisecond.
LEASE_WAIT_WORDS = re.compile(r'^(?:.* · )?offer(?:, (?P<left>\d+(?:\.\d)?) (?P<unit>ms|s) left)?$')
# The longest wait for an offer: RFC 2131 4.1's 64 s backoff and its second of jitter.
LEASE_WAIT_MAX_S = 65


def check_lease_wait(out, tmp):
    """The screendump check_screen_shows left in TMP shows the lease as a live row of the
    Network zone that waits for an offer (LEASE_WAIT_WORDS), its time left within
    LEASE_WAIT_MAX_S and over 0: why not, or None."""
    st = qemu_run.screen_text_module()
    serial = hello_lab.output(out)
    width, height, rgb = st.read_ppm(os.path.join(tmp, 'screen.ppm'))
    shape = st.zoned_shape(serial)
    zones = st.read_zones(rgb, width, height, shape[3], shape[4], code=st.zoned_code(serial))
    rows = [row for zone in zones for row in zone
            if row and row['category'] == 'DHCP' and row['state'] == 'live']
    if len(rows) != 1:
        return 'not one live DHCP row before the lease: %r' % [
            (row['state'], row['label'], row['words']) for zone in zones for row in zone
            if row and row['category'] == 'DHCP']
    # read_zones ends a live row's words with its activity ring's "…".
    wait = LEASE_WAIT_WORDS.match(rows[0]['words'].removesuffix('\u2026'))
    if not wait:
        return 'the lease\'s row says %r, not its wait for an offer' % rows[0]['words']
    if wait.group('left'):
        left = float(wait.group('left')) / (1000 if wait.group('unit') == 'ms' else 1)
        if not 0 < left <= LEASE_WAIT_MAX_S:
            return 'the lease waits %r: not within %d s' % (rows[0]['words'], LEASE_WAIT_MAX_S)
    print('hello_qemu: the lease\'s row before any server: %r' % rows[0]['words'])
    return None


def start_before_discover(watch, start, bound=lambda: True):
    """Once BOUND() (a wait for the image's 169.254/16 address, so that each REQUEST comes
    after it) is true, calls START (dnsmasq's start) DHCP_LEAD_S before the earliest moment
    the client's next DISCOVER may leave, by the DISCOVERs WATCH (a dhcp_watch.Watch) has
    seen: a moment already past waits for that DISCOVER and aims at the one after. The
    DISCOVER's index, or a problem string."""
    if not bound():
        return 'no 169.254/16 address before the DHCP server\'s start'
    while True:
        if not watch.wait_count('discover', 1, 10):
            return 'no DISCOVER on tap0 by now'
        nxt = dhcp_watch.next_discover(watch.times('discover'))
        if isinstance(nxt, str):
            return nxt
        earliest, latest, index = nxt
        if earliest - DHCP_LEAD_S > time.monotonic():
            break
        if not watch.wait_count('discover', index, latest - time.monotonic() + 1):
            return 'no DISCOVER %d by %.1f s after the one before' % (index, latest)
    time.sleep(max(0.0, earliest - DHCP_LEAD_S - time.monotonic()))
    start()
    print('hello_qemu: dnsmasq started %.1f s before DISCOVER %d may leave' % (
        earliest - time.monotonic(), index))
    return index


def check_before_lease(out, date, start_dhcp, tmp=None, watch=None):
    """--rtc DATE's checks, from the ready line on: the image took no time from an
    RTC reading DATE (implausible) and has no lease (no DHCP server yet), so nothing can give
    it a time and /now over its link-local address answers 503 with Retry-After, logged as
    a warning, and with a display (`tmp`, the lab's directory, given) shown on it
    (check_screen_shows); then `start_dhcp()` starts the lease's server (a problem string
    when it could not), the lease comes within LEASE_AFTER_DHCP_S, each REQUEST from 0.0.0.0
    by WATCH (a dhcp_watch.Watch, given), and /now gives NTP's time at the leased address
    (check_time): why not, or None."""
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
    if tmp is not None:
        problem = check_screen_shows(out, tmp, NOW_503_LINE, NO_TIME_STATUS)
        if problem:
            return 'before the lease: ' + problem
        print('hello_qemu: the display shows /now\'s 503 before the lease')
        problem = check_lease_wait(out, tmp)
        if problem:
            return 'before the lease: ' + problem
    started = start_dhcp()
    if isinstance(started, str):
        return started
    lease = wait_console(out, LEASE_LINE, LEASE_AFTER_DHCP_S)
    if not lease:
        return 'no lease within %d s of the DHCP server\'s start' % LEASE_AFTER_DHCP_S
    if watch is not None:
        # RFC 2131 4.1: a REQUEST with ciaddr 0 leaves from 0.0.0.0, also after the image
        # bound its 169.254/16 address (dnsmasq's ping gives that time).
        print('hello_qemu: the lease on tap0: %s' % watch.race())
        if watch.requests_from() != {'0.0.0.0'}:
            return 'REQUESTs from %r, wanted 0.0.0.0 alone' % sorted(watch.requests_from())
    synced = time.monotonic()
    problem = check_time(lease.group(1), None, HOST_ADDR)
    if problem is None:
        print('hello_qemu: the clock set %.1f s after the lease' % (time.monotonic() - synced))
    return problem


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


def save_screen(ppm, target):
    """Keeps the screendump at TARGET as a PNG, and zoomed twice beside it (-x2.png)."""
    st = qemu_run.screen_text_module()
    w, h, rgb = st.read_ppm(ppm)
    st.write_png(target, w, h, rgb)
    zoomed = os.path.splitext(target)[0] + '-x2.png'
    st.write_png(zoomed, w, h, rgb, 2)
    print('hello_qemu: screendump saved as %s and %s' % (target, zoomed))


def check_zoned(st, serial, ppm, status, label, state):
    """The zoned display's screendump (screen_text.read_zones): its status bar matching
    STATUS (a pattern with .match, or TimedStatus), and a line of the Web zone whose label
    matches LABEL in STATE: why not, or None."""
    row = zoned_row(st, serial, ppm, status, label, state)
    return row if isinstance(row, str) else None


def start_key(start):
    """A zone row's start time as a sortable key: an uptime (`+S.mmm`) before any UTC time
    (`HH:MM:SS.mmm`, `~` for an approximate one), each by its seconds; None for no start."""
    start = start.replace('~', '')
    if start.startswith('+'):
        return (0, float(start[1:]))
    parts = start.split(':')
    if len(parts) != 3:
        return None
    return (1, int(parts[0]) * 3600 + int(parts[1]) * 60 + float(parts[2]))


def check_chain(zones):
    """The zoned display's chain (zoned_config::chain): of the Web zone's HTTP rows, one started
    last (of those that started in the same millisecond, any) is marked and no other (hello_web
    makes no request under a request), and beside it at most its connection (a NET row, TCP's or
    QUIC's: its TLS handshake is the connection's, a sibling). Why not, or None."""
    requests = [row for row in zones[0] if row and row['category'] == 'HTTP' and
                start_key(row['start']) is not None]
    if not requests:
        return None
    # Starts in the same millisecond are a tie the screen cannot order: one of them.
    latest = max(start_key(row['start']) for row in requests)
    newest = [row for row in requests if start_key(row['start']) == latest]
    marked = [row for row in requests if row['chain']]
    if len(marked) != 1 or marked[0] not in newest:
        return 'the chain marks %r, not one newest request of %r alone' % (
            [row['label'] for row in marked], [row['label'] for row in newest])
    others = [row for zone in zones[:2] for row in zone
              if row and row['chain'] and row['category'] != 'HTTP']
    if len(others) > 1 or any(row['category'] != 'NET' for row in others):
        return 'the chain marks %r beside the request' % [row['label'] for row in others]
    return None


def check_scan_code(st, serial, rgb, width, height, shown, six_of_link_local=None):
    """With the display line's scan code corner (in the last zone's, or beside the last
    row's): the QR code there reads as `http://` and the IPv4 address the status bar shows,
    or with none, as `http://[` and its IPv6 address `]/`; with a link-local IPv4 address
    (169.254/16) shown and SIX_OF_LINK_LOCAL, the IPv6 address the code holds then instead,
    as `http://[SIX_OF_LINK_LOCAL]/`; and its caption is the name mDNS answers for. Why not,
    or None (none without a corner)."""
    corner = st.zoned_code(serial)
    if not corner:
        return None
    address = re.search(r'\b(\d{1,3}(?:\.\d{1,3}){3})\b', shown)
    # Four groups at least: the uptime's "0:00:12" is not one (the lab's are SLAAC's, eight).
    six = re.search(r'\b([0-9a-f]{1,4}(?::[0-9a-f]{0,4}){3,7})(?=\s|$)', shown)
    shape = st.zoned_shape(serial)
    text, caption = st.read_code(rgb, width, height, corner, shape[3], shape[4])
    url = 'http://' + address.group(1) if address else \
        'http://[%s]/' % six.group(1) if six else None
    if address and address.group(1).startswith('169.254.') and six_of_link_local:
        url = 'http://[%s]/' % six_of_link_local
    if url is None:
        return None if text is None else 'a code %r with no address in the status bar' % text
    if text != url:
        return 'the scan code reads %r, not %s' % (text, url)
    if not re.fullmatch(r'vtr(-\d+)?\.local', caption):
        return 'the scan code\'s caption is %r' % caption
    print('hello_qemu: the scan code reads %s, captioned %s' % (text, caption))
    return None


def zoned_row(st, serial, ppm, status, label, state, start=None):
    """As check_zoned, the line found (read_zones' dict; with START, the one started then),
    or why not."""
    width, height, rgb = st.read_ppm(ppm)
    shape = st.zoned_shape(serial)
    if shape[:2] != (width, height):
        return 'the display is %dx%d, the screendump %dx%d' % (shape[:2] + (width, height))
    shown = st.read_status(rgb, width, height)
    if not status.match(shown):
        return getattr(status, 'problem', None) or \
            'the status bar %r does not match %r' % (shown, status.pattern)
    counts = st.read_counts(rgb, width, height)
    busy = ZONED_COUNTS.match(counts)
    if not busy or int(busy.group('busy')) > 100:
        return 'the status bar\'s counts %r do not match %r' % (counts, ZONED_COUNTS.pattern)
    problem = check_scan_code(st, serial, rgb, width, height, shown)
    if problem:
        return problem
    zones = st.read_zones(rgb, width, height, shape[3], shape[4], code=st.zoned_code(serial))
    print('hello_qemu: the status bar is %r, %r; the zones:\n%s'
          % (shown, counts, st.zones_text(zones, ['Web', 'Network', 'Time'])))
    problem = check_chain(zones)
    if problem:
        return problem
    # A page's tag is a mark, never part of a path shown (zoned_sink's visitor_key).
    tagged = [row['label'] for zone in zones for row in zone if row and 'you=' in row['label']]
    if tagged:
        return 'the display shows a page\'s tag: %r' % tagged
    for row in zones[0]:
        if row and row['state'] == state and re.search(label, row['label']) and \
                start in (None, row['start']):
            return row
    return 'no %s line of the Web zone matching %r%s' % (
        state, label, ' started at %s' % start if start else '')


# The boot's steps (host_log.hpp's log::cat::boot records, with the zoned display), in the
# order they happen; each an aside, so on /log and the display and never on the console. The
# clock's comes with the first NTP adjustment, after the others.
BOOT_STEPS = (r'platform ready, \d+ MiB of memory in \d+ regions', r'NIC up, link up',
              r'listening: HTTP on port 80(, HTTPS on 443)?', r'address %(addr)s')
BOOT_CLOCK = r'clock synchronized by NTP, stratum \d+'
BOOT_CLOCK_LABEL = re.compile(BOOT_CLOCK)
BOOT_LINE = re.compile(r'^(\S+) I boot (.*)$')
# NTP's first adjustment (a step, or with an RTC its move from the RTC's time), whose
# instant the clock's boot line carries; and how far apart the two may print (each record's
# instant read when it was made, the same adjustment's).
STEP_LINE = re.compile(r"^(\S+) I ntp  clock (stepped|moved from .*'s time to NTP's) by ")
BOOT_CLOCK_SLACK_S = 0.01
# How long BootWatch reads /log for the clock's step.
BOOT_WATCH_S = 60


def check_boot_screen(st, serial, ppm, addr):
    """Right after the lease, the Web zone's BOOT rows are the boot's steps (BOOT_STEPS, and
    the clock's when it came already) in order, each a one-shot event, their starts in order;
    a zone too short for all shows the newest of them. Why not, or None."""
    width, height, rgb = st.read_ppm(ppm)
    shape = st.zoned_shape(serial)
    zones = st.read_zones(rgb, width, height, shape[3], shape[4], code=st.zoned_code(serial))
    print('hello_qemu: the first screen\'s zones:\n%s'
          % st.zones_text(zones, ['Web', 'Network', 'Time']))
    rows = [row for row in zones[0] if row and row['category'] == 'BOOT']
    wanted = [re.compile(step % {'addr': re.escape(addr)}) for step in BOOT_STEPS]
    if rows and BOOT_CLOCK_LABEL.match(rows[-1]['label']):  # NTP was that quick
        wanted.append(BOOT_CLOCK_LABEL)
    if all(zones[0]) and 2 <= len(rows) < len(wanted):
        # A zone with no empty row (800x600's Web zone holds 5) shows the newest steps.
        wanted = wanted[len(wanted) - len(rows):]
    if len(rows) != len(wanted) or any(row['state'] != 'event' or not want.match(row['label'])
                                       for row, want in zip(rows, wanted)):
        return 'the Web zone\'s BOOT rows are %r, not the boot\'s steps %r' % (
            [(row['state'], row['label']) for row in rows], BOOT_STEPS)
    starts = [start_key(row['start']) for row in rows]
    print('hello_qemu: the BOOT rows\' starts: %s' % ', '.join(
        repr(row['start']) for row in rows))
    if all(not row['start'] for row in rows):  # a display too narrow for the start column
        return None
    if None in starts or starts != sorted(starts):
        return 'the BOOT rows\' starts %r are not in order' % [row['start'] for row in rows]
    return None


class BootWatch(threading.Thread):
    """GET /log from the lease on, its boot lines (BOOT_LINE: (time, message)) kept, and the
    time of NTP's first adjustment (STEP_LINE), until the clock's boot line (BOOT_CLOCK) or
    BOOT_WATCH_S; `failure` says why the stream could not be read."""

    def __init__(self, addr):
        super().__init__(daemon=True)
        self.addr, self.lines, self.failure, self.stepped = addr, [], None, None

    def run(self):
        c = http.client.HTTPConnection(self.addr, 80, timeout=20)
        deadline = time.monotonic() + BOOT_WATCH_S
        try:
            c.request('GET', '/log', headers={'Host': 'vtr.local',
                                              'Accept': 'text/event-stream'})
            r = c.getresponse()
            if r.status != 200:
                self.failure = 'GET /log: %r' % r.status
                return
            while time.monotonic() < deadline:
                line = r.readline()
                if not line:
                    self.failure = 'GET /log ended'
                    return
                text = hello_lab.SGR.sub('', line.decode('utf-8', 'replace')).rstrip('\r\n')
                found = BOOT_LINE.match(text[5:]) if text.startswith('data:') else None
                stepped = STEP_LINE.match(text[5:]) if text.startswith('data:') else None
                if stepped and self.stepped is None:
                    self.stepped = stepped.group(1)
                if found:
                    self.lines.append(found.groups())
                    if re.fullmatch(BOOT_CLOCK, found.group(2)):
                        return
        except (OSError, http.client.HTTPException) as e:
            self.failure = 'GET /log: %s' % e
        finally:
            c.close()


def check_boot_log(watch, addr, out):
    """What BootWatch read: the boot's steps then the clock's, once each, in order, their
    times in order; and none on the console. Why not, or None."""
    watch.join(BOOT_WATCH_S + 30)
    if watch.is_alive() or watch.failure:
        return watch.failure or 'GET /log still read after %d s' % BOOT_WATCH_S
    wanted = [step % {'addr': re.escape(addr)} for step in BOOT_STEPS] + [BOOT_CLOCK]
    if len(watch.lines) != len(wanted) or any(
            not re.fullmatch(want, message) for (_, message), want in zip(watch.lines, wanted)):
        return '/log\'s boot lines are %r, not the steps %r' % (watch.lines, wanted)
    keys = [start_key(at) for at, _ in watch.lines]
    if None in keys or keys != sorted(keys):
        return '/log\'s boot lines\' times %r are not in order' % [at for at, _ in watch.lines]
    # The steps before the logger carry the instants the console printed for them: the
    # platform's "boot:" total, the NIC's line (each in ms since power-on, the NIC's read
    # just before its line was printed, the record's just after).
    console = hello_lab.plain(out)
    total = re.search(r'^boot: .*, total (\d+\.\d{3}) ms$', console, re.M)
    nic = re.search(r'^virtio-net .* at (\d+) ms since power-on$', console, re.M)
    if not total or not nic:
        return 'the console has no boot timing or NIC line to compare /log\'s boot lines with'
    # On Hyper-V's clock (decision 0208) the "boot:" total is the CPU's, the rest Hyper-V's: the
    # machine's line says how far apart the two read.
    ready = float(total.group(1)) / 1000
    apart = re.search(r'^machine: Hyper-V\'s clock and timer, reading the CPU\'s clock '
                      r'([+-]\d+\.\d{3}) ms$', console, re.M)
    if apart:
        ready += float(apart.group(1)) / 1000
    for key, printed, slack, what in ((keys[0], ready, 0.002, 'ready'),
                                      (keys[1], int(nic.group(1)) / 1000, 0.01, 'NIC')):
        if key[0] != 0 or not -0.001 <= key[1] - printed <= slack:  # each cut to ms
            return 'the %s boot line at %r, the console\'s at %.3f s' % (
                what, watch.lines[0 if what == 'ready' else 1][0], printed)
    stepped = start_key(watch.stepped) if watch.stepped else None
    if stepped is None or stepped[0] != keys[-1][0] or \
            abs(stepped[1] - keys[-1][1]) > BOOT_CLOCK_SLACK_S:
        return 'the clock\'s boot line at %s, NTP\'s adjustment at %s: not one instant' % (
            watch.lines[-1][0], watch.stepped)
    shown = re.search(r' I boot ', hello_lab.plain(out))
    if shown:
        return 'the console printed a boot step: %r' % hello_lab.plain(out)[
            shown.start() - 20:shown.end() + 40]
    say('/log carries the boot\'s steps: %r' % watch.lines)
    return None


# The tag a page adds to its requests (dashboard.html's `you`), as the display finds it.
VISITOR = 'q3t0z7a'
# The tagged requests' targets, and their labels as the display shows them: without the tag.
STREAM_LABEL = r' GET /log HTTP/1\.1$'
TAGGED = ('/metrics?you=%s&t=1' % VISITOR, r' GET /metrics\?t=1')
UNTAGGED = ('/metrics?u=1', r' GET /metrics\?u=1')


def check_visitor(st, serial, ppm):
    """While the tagged stream is held: its line and the tagged GET /metrics are the
    visitor's ("you"), and the GET /metrics from the same address without the tag is not;
    no label shows the tag (zoned_row). Why not, or None."""
    anything = re.compile(r'.*')
    # Its version, or what is left of it where the label column is short (800x600 cuts the
    # tagged label to "HTTP…").
    version = r' (HTTP/1\.1|\S*\u2026)$'
    for label, yours in ((STREAM_LABEL, True), (TAGGED[1] + version, True),
                         (UNTAGGED[1] + version, False)):
        state = 'live' if label == STREAM_LABEL else 'done'
        row = zoned_row(st, serial, ppm, anything, label, state)
        if isinstance(row, str):
            return row
        if row['you'] != yours:
            return 'the display marks %r %s' % (row['label'], 'not as the visitor\'s'
                                                if yours else 'as the visitor\'s')
    return None


def check_live_then_done(addr, tls, out, tmp):
    """A request's line on the zoned display while it is served and after: GET /log held
    open, with a page's tag, is a live line (its ring) and the visitor's, as is a request with
    the same tag and not one without it from the same address; once this side closes the
    stream the same line, by its start time, ends with a check. Why not, or None."""
    st = qemu_run.screen_text_module()
    ppm = os.path.join(tmp, 'live.ppm')
    anything = re.compile(r'.*')
    c = log_connection(addr, tls)
    try:
        c.request('GET', '/log?you=' + VISITOR,
                  headers={'Host': 'vtr.local', 'Accept': 'text/event-stream'})
        r = c.getresponse()
        if r.status != 200 or not r.readline():
            return 'GET /log: %r' % r.status
        for path in (TAGGED[0], UNTAGGED[0]):
            got = _get(addr, path, tls)
            if got[0] != 200:
                return 'GET %s: %r' % (path, got[:2])
        serial = qemu_run.screendump_when_quiet(
            lambda: hello_lab.output(out), lambda: hello_lab.monitor(tmp, 'screendump ' + ppm))
        if serial is None:
            return 'the console never went quiet for a screendump'
        live = zoned_row(st, serial, ppm, anything, STREAM_LABEL, 'live')
        if isinstance(live, str):
            return 'while GET /log streams: ' + live
        problem = check_visitor(st, serial, ppm)
        if problem:
            return 'while GET /log streams: ' + problem
    except (OSError, http.client.HTTPException) as e:
        return 'GET /log: %s' % e
    finally:
        c.close()
    # The stream ends when the server sees the close; its line then takes the check.
    for _ in range(3):
        serial = qemu_run.screendump_when_quiet(
            lambda: hello_lab.output(out), lambda: hello_lab.monitor(tmp, 'screendump ' + ppm))
        if serial is None:
            return 'the console never went quiet for a screendump'
        done = zoned_row(st, serial, ppm, anything, STREAM_LABEL, 'done', live['start'])
        if not isinstance(done, str):
            say('GET /log live on the display, then done: %r' % done['words'])
            return None
        time.sleep(1)
    return 'after GET /log closed: ' + done


def check_screen(out, tmp, image, display, save, wanted, rtc=True):
    """With the console quiet, the log's lines `wanted` (regular expressions, or functions of
    the console's text returning why not) are on it and the screendump is their grid; the
    clock moved from the RTC's time, or without RTC was set by one large step: why not, or
    None."""
    st = qemu_run.screen_text_module()
    ppm = os.path.join(tmp, 'screen.ppm')
    before = qemu_run.screendump_when_quiet(
        lambda: hello_lab.output(out), lambda: hello_lab.monitor(tmp, 'screendump ' + ppm))
    if before is None:
        return 'the console never went quiet for a screendump'
    # The lines wanted are read undecorated (log_lines.py): an operation's end as the line it
    # was before operations, its time after it.
    plain = log_lines.undecorated(st.SGR.sub('', before))
    for want in wanted:
        if callable(want):
            problem = want(plain)
            if problem:
                return problem
        elif not re.search(want, plain, re.MULTILINE):
            return 'no log line matching %r on the console' % want
    moves = re.findall(MOVED_LINE + r'.*$', plain, re.MULTILINE)
    steps = re.findall(r' I ntp  clock stepped by .*$', plain, re.MULTILINE)
    if not rtc:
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
    width, height, _ = st.read_ppm(ppm)
    scale = max(1, min(width // 1280, height // 720))
    if st.zoned_shape(before):
        # The zoned display (web::zoned_display): its status bar, and the requests' lines
        # ended with a check.
        problem = check_zoned(st, before, ppm,
                              TimedStatus((width - 320 * scale) // (8 * scale), zoned=True),
                              r' GET /\S* HTTP/(1\.1( TLS)?|2)$', 'done')
        if problem:
            return problem
    else:
        # The grid's columns: text_grid's 8-pixel cells at its scale (grid.hpp's layout).
        status = TimedStatus(width // (8 * scale))
        if not st.check(before, ppm, out=lambda s: print('hello_qemu: ' + s), console=True,
                        status=status):
            return status.problem or 'the screendump is not the event log the console shows'
    # After the clock was set, the console's lines show UTC, as the display's do.
    if not re.search(r'^[0-2]\d:[0-5]\d:[0-5]\d\.\d{3} I http ' + PEER +
                     r' GET /ntp' + EITHER + '200 ', plain, re.MULTILINE):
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


def check_display(doc, zoned):
    """/metrics' display object (the zoned display's paint task) in `doc`: with a zoned
    display (`zoned`), frames drawn, the longest frame no shorter than the mean and the mean
    above 0, printed once with the rate over the uptime; without one, no object. A problem,
    or None."""
    display = doc.get('display')
    if not zoned:
        return None if display is None else '/metrics: a display object %r without a zoned ' \
            'display' % display
    if display is None:
        return '/metrics: no display object with a zoned display'
    if display['frames'] < 1 or display['frame_ns_mean'] <= 0 or \
            display['frame_ns_max'] < display['frame_ns_mean']:
        return '/metrics: display %r' % display
    print('hello_qemu: display: %d frames in %.1f s (%.1f a second), longest %.2f ms, mean '
          '%.2f ms; %d paints found nothing' % (
              display['frames'], doc['uptime_s'], display['frames'] / doc['uptime_s'],
              display['frame_ns_max'] / 1e6, display['frame_ns_mean'] / 1e6, display['still']))
    return None


def check_memory(addr, zoned=None):
    """After the run's requests and 3 s idle, /metrics' memory gauges (amendment A3): the
    page heap's pages held, the executor core's chunks, each listed pool in order with
    its buffers' size and strides, none unlisted and the request arenas back to at most
    their spare; each pool is printed. With `zoned` not None, the same document's display
    object (check_display). A problem, or None."""
    time.sleep(3)  # the connections' slots and buffers go back (the orphan drain is 2 s)
    got = _get(addr, '/metrics', None, {'Accept': 'application/json'})
    try:
        doc = json.loads(got[1]) if got[0] == 200 else {}
        memory = doc['memory'] if got[0] == 200 else None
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
    return None if zoned is None else check_display(doc, zoned)


def parse_args(argv=None):
    """The options (the docstring says what each asks), refused where one lacks another."""
    ap = hello_lab.arguments(__doc__)
    ap.add_argument('--https', action='store_true')
    ap.add_argument('--h3', action='store_true')
    ap.add_argument('--image-https', action='store_true')
    ap.add_argument('--mdns', metavar='NAME')
    ap.add_argument('--ipv6', action='store_true')
    ap.add_argument('--error-page', action='store_true')
    ap.add_argument('--async-frames', action='store_true')
    ap.add_argument('--display', metavar='DEVICE')
    ap.add_argument('--save-screen', metavar='PNG')
    ap.add_argument('--memory', action='store_true')
    one = ap.add_mutually_exclusive_group()
    for flag in ('--dns6-only', '--dns6-late', '--dns4-only', '--mdns-conflict', '--ipv6-code'):
        one.add_argument(flag, action='store_true')
    args = ap.parse_args(argv)
    for rule, broken in (('--h3 needs --https', args.h3 and not args.https),
                         ('--ipv6-code needs --ipv6 and --display',
                          args.ipv6_code and not (args.ipv6 and args.display)),
                         ('--save-screen needs --display', args.save_screen and not args.display),
                         ('--dns6-only and --dns6-late need --ipv6',
                          (args.dns6_only or args.dns6_late) and not args.ipv6),
                         ('--dns4-only is for a lab without --ipv6', args.dns4_only and args.ipv6),
                         ('--mdns-conflict needs --mdns and --https, without --ipv6',
                          args.mdns_conflict and
                          not (args.mdns and args.https and not args.ipv6))):
        if broken:
            ap.error(rule)
    return args


def must(problem):
    """A check's answer, why not or None: raises RuntimeError with the first."""
    if problem:
        raise RuntimeError(problem)


def say(text):
    print('hello_qemu: ' + text)


CHECKS = [('/', 200, 'Hello from vtr!\n'), ('/items/1', 200, '{"id":1,"name":"serve"}'),
          ('/items/9', 404, None)]


class Run:
    """One boot of the image in its lab, and the steps the scenarios share."""

    def __init__(self, args, lab, curl_h3=None):
        self.args = args
        self.lab = lab
        self.curl_h3 = curl_h3
        self.out = lab.console(args.keep_console)
        self.source = HOST_ADDR6 if args.ipv6 else HOST_ADDR
        # The name the image ends up answering for: NAME-2 when the rival holds NAME (RFC 6762
        # 9). A ready line comes at the first serving state, by NAME while the image has only
        # its IPv6 link-local address, and a fresh one when the rename to NAME-2 is served:
        # wait_ready() waits for that one.
        self.served = args.mdns + '-2' if args.mdns_conflict else args.mdns
        self.rival = None
        self.guest = None
        self.started = None
        self.ready = None
        self.addr = None
        self.schemes = [None]  # what get() takes: plain HTTP, then HTTPS's context
        self.boot_watch = None  # with a zoned display, /log's boot lines from the lease on
        # With --rtc DATE, tap0's DHCP from before power-on (dhcp_watch.Watch).
        self.dhcp = None

    def console(self):
        return hello_lab.output(self.out)

    def has_rtc(self):
        """Whether the image takes the time from an RTC (not with --rtc none:WHY)."""
        return self.args.rtc is None or self.args.rtc[0] != 'none'

    def boot(self):
        args = self.args
        if args.mdns_conflict:
            # Holding the name's A record before the image is up (mdns_rival.py says why that
            # alone).
            self.rival = mdns_rival.Rival('tap0', args.mdns, HOST_ADDR)
        date = args.rtc[1] if args.rtc and args.rtc[0] == 'date' else None
        if date:
            self.dhcp = dhcp_watch.Watch('tap0', hello_lab.MAC)
        self.guest = subprocess.Popen(
            hello_lab.boot_command(args.image, args.arch, self.lab.tmp, args.display, args.cpu,
                                   date), stdout=self.out, stderr=subprocess.STDOUT)
        self.started = time.monotonic()

    def stop(self):
        if self.guest:
            self.guest.kill()
            self.guest.wait()
        if self.rival:
            self.rival.stop()
        if self.dhcp:
            self.dhcp.stop()
        self.lab.stop()

    def wait_ready(self):
        """Waits for the ready line, with every --expect text by then."""
        pattern = re.compile(MDNS_READY % re.escape(self.served)) if self.served else READY
        self.ready = hello_lab.wait_console(self.out, pattern,
                                            60 if self.args.arch == 'x86_64' else 180, self.guest)
        if not self.ready:
            raise RuntimeError('no ready line on the console')
        absent = hello_lab.missing_texts(self.args.expect, self.console())
        if absent:
            raise RuntimeError('not on the console: %r' % absent)

    def find(self):
        """wait_ready(), then the image's address and the console's limits line."""
        self.wait_ready()
        if self.served:
            # Found by name: a multicast query, confirmed by dig sent to the responder.
            boot_ms = int(self.ready.group(1))
            self.addr = netns.resolve(self.served, time.time() + 20)
            if not self.addr.startswith('192.168.100.') or self.addr == HOST_ADDR:
                raise RuntimeError('%s.local resolved to %s, not the lease' % (self.served,
                                                                               self.addr))
            say('%s.local resolves to %s' % (self.served, self.addr))
        else:
            self.addr, boot_ms = self.ready.group(1), int(self.ready.group(2))
        say('ready at %s, %d ms since power-on (%.1f s after QEMU started)' %
            (self.addr, boot_ms, time.monotonic() - self.started))
        must(check_limits_line(self.console(), self.args.image_https))

    def check_https(self):
        """--https's certificate, and --h3's HTTP/3."""
        if self.args.ipv6:
            wait_reissued(self.out)
        tls, pem, pin = check_self_signed(self.addr, self.out, self.lab.tmp, CHECKS)
        self.schemes.append(tls)
        if not self.args.h3:
            return
        # With --ipv6, HTTP/3 at the SLAAC address too, on the one dual-stack socket
        # (decision 0108 items 14 and 29), and the same Alt-Svc on IPv6 TCP.
        hosts = [self.addr] + ([slaac_line(self.out).group(1)] if self.args.ipv6 else [])
        announced = [tuple(get(host, '/', scheme, ('Alt-Svc',))[2]['Alt-Svc']
                           for scheme in self.schemes) for host in hosts]
        if announced[-1] != announced[0]:
            raise RuntimeError('Alt-Svc over IPv6 TCP %r, over IPv4 %r' % (announced[-1],
                                                                           announced[0]))
        if self.args.ipv6:
            say('Alt-Svc over IPv6 TCP as over IPv4')
        must(h3_fetch.check_host(hosts, 443, CHECKS, pem, pin, announced[0], say))
        if self.curl_h3:  # curl, on hello-web's HTTP/3 (0222)
            must(h3_fetch.check_curl(self.curl_h3, hosts, 443, CHECKS, pem, pin, say,
                                     tempfile.mkdtemp(dir=self.lab.tmp)))

    def check_routes(self):
        """Step 1 without /fail: the image found, its names, its certificate, its routes;
        with a zoned display, first the boot's steps on its first screen and /log's watch."""
        self.find()
        st = qemu_run.screen_text_module()
        if self.args.display and st.zoned_shape(self.console()):
            self.boot_watch = BootWatch(self.addr)
            self.boot_watch.start()
            ppm = os.path.join(self.lab.tmp, 'first.ppm')
            serial = qemu_run.screendump_when_quiet(
                lambda: hello_lab.output(self.out),
                lambda: hello_lab.monitor(self.lab.tmp, 'screendump ' + ppm))
            if serial is None:
                raise RuntimeError('the console never went quiet for the first screendump')
            must(check_boot_screen(st, serial, ppm, self.addr))
        if self.args.mdns:
            must(check_dns_sd(self.addr, self.args.mdns, self.args.https))
        if self.args.https:
            self.check_https()
        for scheme in self.schemes:
            name = 'https' if scheme else 'http'
            for path, status, body in CHECKS:
                got = get(self.addr, path, scheme)
                if got[0] != status or (body is not None and got[1] != body):
                    raise RuntimeError('GET %s (%s): %r, wanted %r %r' % (path, name, got,
                                                                          status, body))
                say('GET %s %d (%s)' % (path, status, name))


# The scenarios, each a run from the guest's start on: why it failed, or None (or a
# RuntimeError saying so).

def scenario_before_lease(run):
    """--rtc DATE."""
    run.wait_ready()
    return check_before_lease(
        run.out, run.args.rtc[1],
        lambda: start_before_discover(
            run.dhcp, lambda: run.lab.start_dnsmasq(ping=True),
            lambda: wait_console(run.out, LINK_LOCAL4_LINE, LINK_LOCAL4_S)),
        run.lab.tmp if run.args.display else None, run.dhcp)


def scenario_mdns_conflict(run):
    """--mdns-conflict."""
    run.find()
    return mdns_rival.check_renamed(run.args.mdns, run.addr, 443, run.console, run.lab.tmp,
                                    run.rival, run.addr, say) or \
        check_ready_lines(run.console(), run.args.mdns)


def scenario_dns6_only(run):
    """--dns6-only."""
    run.check_routes()
    return check_dns6_only(run.addr, run.lab.dnsmasq_log())


CLAIM_START = re.compile(r'^\S+ [A-Z] mdns > #(\d+) claim ', re.MULTILINE)
CLAIM_END = re.compile(r'^\S+ [A-Z] mdns < #(\d+) ', re.MULTILINE)
# How long scenario_dns6_late waits for the responder's claims to end: a claim's probes and
# announcements take about 3 s (RFC 6762 8.1, 8.3).
CLAIMS_ENDED_S = 10


def wait_claims_ended(out, wait_s):
    """Waits up to WAIT_S for the console to show a claim of the responder and every claim it
    began ended (served or cancelled), so that it has nothing due: whether it did."""
    deadline = time.monotonic() + wait_s
    while True:
        text = hello_lab.plain(out)
        begun = set(CLAIM_START.findall(text))
        if begun and begun <= set(CLAIM_END.findall(text)):
            return True
        if time.monotonic() > deadline:
            return False
        time.sleep(0.1)


def scenario_dns6_late(run):
    """--dns6-late: the lease is bound and the IPv4 hook has run when RAs and DHCPv6 start, so
    only the IPv6 hook can tell the image that a DNS server has come. They start once the
    responder's claims have ended: one still announcing (the lease's address claimed after
    vtr.local was served) wakes the responder by its own timer, which then reads the new
    address itself before the hook can tell it."""
    run.check_routes()
    if re.search(r'DHCP(REPLY|ADVERTISE)|RTR-ADVERT', run.lab.dnsmasq_log()):
        return 'dnsmasq sent an RA or answered DHCPv6 before the routes'
    if not wait_claims_ended(run.out, CLAIMS_ENDED_S):
        return 'the responder\'s claims had not ended %.0f s after the routes' % CLAIMS_ENDED_S
    run.lab.start_dnsmasq(ipv6=True)
    # The image is judged from the first RA on: dnsmasq picks its moment.
    began = time.monotonic()
    if not run.lab.wait_first_ra():
        return 'dnsmasq sent no RA in %.0f s' % hello_lab.FIRST_RA_S
    say('RAs and DHCPv6 start after the routes, the first RA %.1f s after dnsmasq' %
        (time.monotonic() - began))
    return check_announced_late(run.out) or check_dns6_only(run.addr, run.lab.dnsmasq_log())


# The console's line for web::link_local's address (link_local_qemu_test.py's CLAIMED).
LINK_LOCAL4_LINE = re.compile(r'^link-local address (169\.254\.\d+\.\d+) at \d+ ms since '
                              r'power-on$', re.M)
# How long after the SLAAC line the image may take to bind its link-local IPv4 address (the
# option's wait for a lease).
LINK_LOCAL4_S = 30


def scenario_ipv6_code(run):
    """--ipv6-code: no IPv4 lease (dnsmasq ignores DHCPv4), so the image binds a 169.254/16
    address; the scan code then holds the SLAAC address, `http://[ADDR]/` (version 3), read
    back from a screendump (check_scan_code), not the link-local IPv4 address the status bar
    shows."""
    slaac = slaac_line(run.out).group(1)
    if not wait_console(run.out, LINK_LOCAL4_LINE, LINK_LOCAL4_S):
        return 'no link-local IPv4 address on the console'
    if LEASE_LINE.search(output(run.out)):
        return 'a lease from a DHCP server that ignores the image'
    st = qemu_run.screen_text_module()
    ppm = os.path.join(run.lab.tmp, 'screen.ppm')
    serial = qemu_run.screendump_when_quiet(
        lambda: hello_lab.output(run.out),
        lambda: hello_lab.monitor(run.lab.tmp, 'screendump ' + ppm))
    if serial is None:
        return 'the console never went quiet for a screendump'
    if not st.zoned_code(serial):
        return 'the display line names no scan code corner'
    width, height, rgb = st.read_ppm(ppm)
    shown = st.read_status(rgb, width, height)
    if '169.254.' not in shown:
        return 'the status bar %r shows no link-local IPv4 address' % shown
    problem = check_scan_code(st, serial, rgb, width, height, shown, slaac)
    if problem is None and run.args.save_screen:
        save_screen(ppm, run.args.save_screen)
    return problem


def scenario_dns4_only(run):
    """--dns4-only."""
    run.check_routes()
    return check_dns4_only(run.addr, run.lab.dnsmasq_log())


def scenario_whole(run):
    """Every step of the docstring, with what the other options add to them."""
    args = run.args
    run.check_routes()
    # The 115,200-baud console falls behind the routes' burst and drops lines behind its own
    # queue (the display and the feed do not: check_ring_kept below); /fail's lines, which
    # LOG_LINES needs on it, go out once it has caught up.
    wait_settled(run.out, SETTLED_S, SETTLE_WAIT_S)
    must(check_fail(run.addr, args.error_page, args.async_frames))
    synced = time.monotonic()
    for scheme in run.schemes:
        must(check_time(run.addr, scheme, run.source, run.has_rtc()) or
             check_dashboard(run.addr, scheme))
    say('the clock set %.1f s after the routes' % (time.monotonic() - synced))
    if run.boot_watch:
        must(check_boot_log(run.boot_watch, run.addr, run.out))
    # Seconds after the routes' burst: the console has sent its warning by now if there was
    # one.
    must(check_ring_kept(run.out, 'the routes, /fail and the clock\'s requests'))
    must(check_acked(run.addr, None, run.out))
    # After /now's 503: these take seconds, in which the clock would be set.
    if args.ipv6:
        must(check_ipv6(run.out, args.mdns, run.addr, args.https, run.lab.tmp))
    run.lab.stop()
    got = get(run.addr, '/now')
    # offset_s is what the last adjustment left, never the step off the RTC's seed
    # (decision 0108 amendment A5), as in the synchronized check above.
    late = ntp_peer.time_problem(got[1]) if got[0] == 200 else 'GET /now: %r' % (got,)
    if late:
        return 'with the NTP server and DNS gone: ' + late
    say('GET /now 200 with the NTP server and DNS gone (holdover)')
    # One ready line, by the name: no rename, and any probe after the first serving state (an
    # address that came after it) names the same name.
    ready_names = re.findall(r'^ready: (\S+)\.local serving', run.console(), re.M)
    if args.mdns and ready_names != [args.mdns]:
        return 'ready lines by %r, wanted one, by %s' % (ready_names, args.mdns)
    if args.display:
        must(check_screen(run.out, run.lab.tmp, args.image, args.display, args.save_screen,
                          wanted_lines(run), run.has_rtc()))
        if qemu_run.screen_text_module().zoned_shape(run.console()):
            must(check_live_then_done(run.addr, None, run.out, run.lab.tmp))
    zoned = qemu_run.screen_text_module().zoned_shape(run.console()) is not None
    return check_memory(run.addr, zoned) if args.memory else None


def wanted_lines(run):
    """The log lines the console must hold after scenario_whole's requests."""
    args = run.args
    wanted = [line % {'source': re.escape(run.source)} for line in LOG_LINES]
    if not run.has_rtc():
        wanted[wanted.index(RTC_LINE)] = NO_RTC_LINE % re.escape(args.rtc[1])
    wanted += (MDNS_LOG_LINES if args.mdns else []) + (IPV6_LOG_LINES if args.ipv6 else [])
    wanted += HTTPS_LOG_LINES if args.https else []
    if not UNSYNCED_SEEN:
        wanted.remove(NOW_503_LINE)
    if not RTC_SEEN:
        wanted.remove(NOW_RTC_LINE)
        say('the clock was set before the first GET /now (no RTC line)')
    return wanted


def scenario_of(args):
    """The scenario the options ask for."""
    if args.rtc and args.rtc[0] == 'date':
        return scenario_before_lease
    for asked, scenario in ((args.mdns_conflict, scenario_mdns_conflict),
                            (args.dns6_only, scenario_dns6_only),
                            (args.dns6_late, scenario_dns6_late),
                            (args.dns4_only, scenario_dns4_only),
                            (args.ipv6_code, scenario_ipv6_code)):
        if asked:
            return scenario
    return scenario_whole


def main():
    args = parse_args()
    if not ntp_peer.available():
        print('SKIP: chronyd not installed')
        sys.exit(77)
    curl_h3 = h3_fetch.curl_h3() if args.h3 else None
    scenario = scenario_of(args)
    # With --dns6-only the lease names no DNS server.
    lab = hello_lab.Lab(ipv6=args.ipv6, lease_dns=not (args.dns6_only or args.dns6_late))
    # With --dns6-late, no RA or DHCPv6 until the image serves its routes; with --rtc DATE, no
    # dnsmasq at all until /now has answered 503.
    if scenario is not scenario_before_lease:
        lab.start_dnsmasq(ipv6=args.ipv6 and not args.dns6_late, lease=not args.ipv6_code)
    run = Run(args, lab, curl_h3)
    try:
        run.boot()
        problem = scenario(run)
    except RuntimeError as e:
        problem = str(e)
    finally:
        run.stop()
    if problem:
        # The whole console: a failure's cause may be at boot, long before its last lines.
        sys.stdout.write(run.console())
        sys.stdout.write(lab.dnsmasq_log()[-2000:])
        sys.exit('hello_qemu FAILED: ' + problem)
    lab.done()
    if args.h3 and curl_h3 is None:
        # Every other check has run; exit 77 as hello_linux_test.py does, so a skip is never
        # a pass.
        print('SKIP: every other check passed; not run: curl with HTTP/3 is not built '
              '(tools/interop/fetch-curl-h3.sh, decision 0222)')
        sys.exit(77)
    print('hello_qemu ok: %s, %.1f s' % (args.arch, time.monotonic() - run.started))


if __name__ == '__main__':
    main()
