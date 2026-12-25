#!/usr/bin/env python3
"""Native events_app coroutine/fetch wiring, on both UEFI architectures.

Uses the real TAP lab and DHCP-selected DNS; outgoing fetch is plain HTTP.

With --ipv6 (hello_web_events6_qemu: hello_web_events6, whose host builds fetcher6_for),
the lab has IPv6 instead: dnsmasq's lease names no DNS server, and its RAs (SLAAC, the
Other flag) and stateless DHCPv6 name HOST_ADDR6, which answers upstream.test with an AAAA
record (HOST_ADDR6) and an A record (HOST_ADDR). Once the image has its SLAAC address and
DHCPv6's DNS server, with upstream.test listening on HOST_ADDR6 alone (the IPv4 connection
refused: Happy Eyeballs may try either first), GET /fetch is upstream.test's Date over IPv6
from the SLAAC address, looked up at DHCPv6's server from that address (dnsmasq's query
log); then, with
upstream.test listening on HOST_ADDR alone, the IPv6 connection refused, over IPv4 from the
leased address.

With --display DEVICE (hello_web_events_qemu: hello_web_events selects the display but not
web::zoned_display, so its log is text_grid's grid), once the fetches are done and the
console is quiet, QEMU's screendump is the grid the console's lines draw, pixel for pixel
(hello_qemu_test.check_screen_shows, screen_text's console replay), its status line that
of a host with no NTP and a row showing a fetch's 200.

usage: events_qemu_test.py IMAGE [--arch x86_64|aarch64] [--keep-console FILE] [--ipv6]
       [--display DEVICE] (hello_lab.py's options)
"""
from contextlib import closing
import http.client
import os
import re
import ssl
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hello_lab  # noqa: E402  (first: it finds the tools' modules)
import hello_qemu_test as hello  # noqa: E402
from events_linux_test import Upstream  # noqa: E402
from hello_lab import HOST_ADDR, HOST_ADDR6, plain, wait_for  # noqa: E402
import netns  # noqa: E402

# The UEFI host's lines: the lease, the SLAAC address (host_ipv6.hpp) and the event log's
# DHCPv6 DNS server (hello_qemu_test.py reads the same lines).
LEASE_LINE = r'^address (192\.168\.100\.\d+) at '
SLAAC_LINE = r'IPv6 address (fd00:76:74:0:[0-9a-f:]+) at \d+ ms since power-on'
DNS6_LINE = r' I dhcp DHCPv6 DNS server ' + re.escape(HOST_ADDR6) + '$'


def fetch(address, upstream, peer=None):
    """The route copies the Date from exactly one completed upstream request, which came
    from PEER (upstream.peers' form), by default the leased IPv4 address on a dual-stack
    socket."""
    before = len(upstream.peers)
    got = hello.get(address, '/fetch')
    if len(upstream.peers) != before + 1 or got != (200, upstream.dates[-1]):
        raise RuntimeError('fetch did not copy upstream Date: %r, peers %r, dates %r' %
                           (got, upstream.peers, upstream.dates))
    wanted = '::ffff:' + address if peer is None else peer
    if upstream.peers[-1] != wanted:
        raise RuntimeError('upstream peer %s, not %s' % (upstream.peers[-1], wanted))


def resolver(answer):
    """Zero-TTL DNS answers let the next fetch observe refusal and recovery."""
    return netns.Dnsmasq(dns_port=53, extra=[
        '--no-resolv', '--no-hosts', '--address=/upstream.test/' + answer,
        '--dhcp-option=option:dns-server,' + HOST_ADDR, '--log-queries', hello_lab.NO_PING])


def throw_then_fetch(address, upstream):
    """Consume the 500 and fetch successfully on the very same TCP connection."""
    before = len(upstream.peers)
    with closing(http.client.HTTPConnection(address, 80, timeout=20)) as connection:
        connection.connect()
        connected = connection.sock
        # HTTPConnection normally reconnects after a Connection: close response.
        connection.auto_open = False
        connection.request('GET', '/fetch/fail', headers={'Host': 'vtr.local'})
        response = connection.getresponse()
        response.read()
        if response.status != 500 or len(upstream.peers) != before + 1:
            raise RuntimeError('awaited throw did not fetch then answer 500')
        if connection.sock is not connected:
            raise RuntimeError('awaited throw closed the HTTP connection')
        connection.request('GET', '/fetch', headers={'Host': 'vtr.local'})
        response = connection.getresponse()
        body = response.read().decode('utf-8', 'replace')
        if response.status != 200 or len(upstream.peers) != before + 2 or \
                body != upstream.dates[-1] or connection.sock is not connected:
            raise RuntimeError('same-connection fetch after awaited throw: %r' %
                               ((response.status, body),))


def exercise(address, upstream, out, guest):
    got = hello.get(address, '/', fields=('Date',))
    if got != (200, 'Hello from vtr!\n', {'Date': None}):
        raise RuntimeError('no-clock HTTP greeting/Date: %r' % (got,))
    throw_then_fetch(address, upstream)
    # A separate connection still works after the throw and persistent fetch.
    fetch(address, upstream)
    ticks = hello.get(address, '/ticks')
    if ticks != (200, 'event:tick\ndata:1\n\nevent:tick\ndata:2\n\nevent:tick\ndata:3\n\n'):
        raise RuntimeError('ticks: %r' % (ticks,))
    # Close a live stream repeatedly: exceeding the connection budget exposes leaked slots.
    for _ in range(10):
        events = hello.read_log(address, None, 1)
        if isinstance(events, str):
            raise RuntimeError(events)
    tls = ssl.create_default_context(cafile=os.path.join(HERE, '../../web-app/tests/test_ca.pem'))
    tls.minimum_version = ssl.TLSVersion.TLSv1_3
    # The given test certificate names vtr.local, not the lease address.
    tls.check_hostname = False
    got = hello.get(address, '/', tls, fields=('Date',))
    if got != (200, 'Hello from vtr!\n', {'Date': None}):
        raise RuntimeError('no-clock HTTPS greeting/Date: %r' % (got,))
    wait_for(out, guest, r'GET /fetch/fail HTTP/1.1 threw: 500',
             time.monotonic() + 5, 'awaited throw log')
    lines = plain(out)
    if len(re.findall(r'GET /fetch/fail HTTP/1.1 threw: 500', lines)) != 1:
        raise RuntimeError('awaited throw was not logged exactly once')
    # The lookup's end, undecorated (log_lines.py).
    if not re.search(r'dns  A upstream\.test → ' + re.escape(HOST_ADDR),
                     hello_lab.log_lines.undecorated(lines)):
        raise RuntimeError('missing fetch DNS event')


def resolver6():
    """--ipv6's dnsmasq: a lease naming no DNS server; RAs and stateless DHCPv6 naming
    HOST_ADDR6, where upstream.test has an AAAA record and an A record."""
    return netns.Dnsmasq(dns_port=53, extra=[
        '--no-resolv', '--no-hosts', '--address=/upstream.test/' + HOST_ADDR6,
        '--address=/upstream.test/' + HOST_ADDR, '--dhcp-option=option:dns-server',
        '--enable-ra', '--dhcp-range=::,constructor:tap0,ra-stateless,64,10m',
        '--dhcp-option=option6:dns-server,[%s]' % HOST_ADDR6, '--log-queries',
        hello_lab.NO_PING])


def main6(args):
    """--ipv6 (the docstring)."""
    lab = hello_lab.Lab(ipv6=True, ntp=False)
    started = time.monotonic()
    out = lab.console(args.keep_console)
    dns = resolver6()
    # IPv6 alone first: RFC 6724's default policy ranks IPv4 above a unique local address,
    # so with both open the race's winner would depend on which answer came first.
    upstream = Upstream(dual=False, address=HOST_ADDR6)
    guest = subprocess.Popen(hello_lab.boot_command(args.image, args.arch, lab.tmp, cpu=args.cpu),
                             stdout=out, stderr=subprocess.STDOUT)
    try:
        address = wait_for(out, guest, LEASE_LINE, started + 45, 'lease').group(1)
        slaac = wait_for(out, guest, SLAAC_LINE, started + 45, 'SLAAC address').group(1)
        wait_for(out, guest, DNS6_LINE, started + 45, 'DHCPv6 DNS server')
        if re.search(r'option:\s+6 dns-server', dns.read_log()):
            raise RuntimeError('the lease named a DNS server (dnsmasq sent option 6)')
        fetch(address, upstream, slaac)
        asked = re.findall(r'query\[(A|AAAA)\] upstream\.test from (\S+)', dns.read_log())
        if ('AAAA', slaac) not in asked:
            raise RuntimeError('no AAAA query from %s at DHCPv6\'s server: %r' % (slaac, asked))
        print('events6_qemu: fetched over IPv6 from %s, looked up at DHCPv6\'s %s' %
              (slaac, HOST_ADDR6))
        upstream.stop()
        upstream = None  # not stopped twice if the next one cannot bind
        upstream = Upstream(dual=False, address=HOST_ADDR)
        fetch(address, upstream, address)
        print('events6_qemu: with IPv6 refused, fetched over IPv4 from %s' % address)
    except Exception:
        print(plain(out)[-5000:])
        raise
    finally:
        guest.kill()
        guest.wait()
        if upstream:
            upstream.stop()
        dns.stop()
        out.close()
    lab.done()
    print('events6_qemu ok: %s, %.1f s' % (args.arch, time.monotonic() - started))


# With --display: the status line of a host with no web::ntp (format_status: the address, the
# uptime, the requests' count, NTP not synchronized), and a fetch's end on a row of the grid.
GRID_STATUS = re.compile(
    r'vtr  192\.168\.100\.\d+  up \d+:[0-5]\d:[0-5]\d  requests \d+  ntp not synchronized$')
GRID_FETCH_LINE = r' GET /fetch HTTP/1\.1 200 '


def parse_args():
    """hello_lab.py's options, --ipv6 and --display, from sys.argv."""
    parser = hello_lab.arguments(__doc__)
    parser.add_argument('--ipv6', action='store_true', help='the IPv6 lab (the docstring)')
    parser.add_argument('--display', metavar='DEVICE',
                        help='QEMU\'s display device: the text grid\'s screendump is checked '
                             'against the console\'s lines (the docstring)')
    return parser.parse_args()


def main():
    args = parse_args()
    if args.ipv6:
        main6(args)
        return
    lab = hello_lab.Lab(ntp=False)
    started = time.monotonic()
    out = lab.console(args.keep_console)
    dns = resolver(HOST_ADDR)
    upstream = Upstream(dual=True)
    guest = subprocess.Popen(hello_lab.boot_command(args.image, args.arch, lab.tmp, args.display,
                                                    cpu=args.cpu),
                             stdout=out, stderr=subprocess.STDOUT)
    try:
        leased = wait_for(out, guest, r'^address (192\.168\.100\.\d+) at ', started + 45, 'lease')
        address = leased.group(1)
        wait_for(out, guest, r'ready: serving HTTP on http://', started + 50, 'HTTP listener')
        absent = hello_lab.missing_texts(args.expect, plain(out))
        if absent:
            raise RuntimeError('not on the console: %r' % absent)
        exercise(address, upstream, out, guest)
        upstream.stop()
        upstream = None
        if hello.get(address, '/fetch')[0] != 502:
            raise RuntimeError('refused upstream did not yield 502')
        upstream = Upstream(dual=True)
        fetch(address, upstream)
        if not re.search(r'query\[A\] upstream\.test from ' + re.escape(address),
                         dns.read_log()):
            raise RuntimeError('lease-selected DNS did not receive the fetch query')
        dns.stop()
        dns = resolver('')  # dnsmasq's local NXDOMAIN answer.
        before = len(upstream.peers)
        if hello.get(address, '/fetch')[0] != 502 or len(upstream.peers) != before:
            raise RuntimeError('resolver failure did not yield 502 without HTTP')
        dns.stop()
        dns = resolver(HOST_ADDR)
        fetch(address, upstream)
        wait_for(out, guest, r'(?:GET /fetch HTTP/1.1 200[\s\S]*?){4}',
                 time.monotonic() + 5, 'four completed successful fetch logs')
        # Each request's end, undecorated (log_lines.py): its time after the status.
        lines = hello_lab.log_lines.undecorated(plain(out))
        for status, count in ((200, 4), (502, 2)):
            if len(re.findall(r'GET /fetch HTTP/1.1 %d ' % status, lines)) != count:
                raise RuntimeError('fetch status %d not logged exactly %d times' %
                                   (status, count))
        # The upstream fetch is an operation under the request that made it (decision 0244:
        # the handler's web::cause): its start names the request's number as its parent. The
        # request's own start names its connection ("(in #4)", decision 0244 A1).
        shown = plain(out)
        parents = set(re.findall(r'^\S+ I http > #(\d+) \S+ GET /fetch HTTP/1\.1(?: \(in #\d+\))?$',
                                 shown, re.M))
        children = re.findall(r'^\S+ I http > #\d+ GET upstream\.test/ \(in #(\d+)\)$', shown,
                              re.M)
        if not children or not set(children) <= parents:
            raise RuntimeError('no fetch logged under its request: requests %s, fetches under '
                               '%s' % (sorted(parents), children))
        print('events_qemu: %d fetches logged under their requests' % len(children))
        if args.display:
            problem = hello.check_screen_shows(out, lab.tmp, GRID_FETCH_LINE, GRID_STATUS)
            if problem:
                raise RuntimeError('the display: ' + problem)
            print('events_qemu: the display is the text grid the console\'s lines draw')
    except Exception:
        print(plain(out)[-5000:])
        raise
    finally:
        guest.kill()
        guest.wait()
        if upstream:
            upstream.stop()
        dns.stop()
        out.close()
    lab.done()
    print('events_qemu ok: %s, %.1f s' % (args.arch, time.monotonic() - started))


if __name__ == '__main__':
    main()
