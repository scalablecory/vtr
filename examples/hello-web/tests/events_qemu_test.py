#!/usr/bin/env python3
"""Native events_app coroutine/fetch wiring, on both UEFI architectures.

Uses the real TAP lab and DHCP-selected DNS; outgoing fetch is plain HTTP.
"""
from contextlib import closing
import http.client
import os
import re
import ssl
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import hello_qemu_test as hello  # noqa: E402
from events_linux_test import Upstream  # noqa: E402
from link_local_qemu_test import plain, wait_for  # noqa: E402
import netns  # noqa: E402
import qemu_run  # noqa: E402


def fetch(address, upstream):
    """The route copies the Date from exactly one completed upstream request."""
    before = len(upstream.peers)
    got = hello.get(address, '/fetch')
    if len(upstream.peers) != before + 1 or got != (200, upstream.dates[-1]):
        raise RuntimeError('fetch did not copy upstream Date: %r, peers %r, dates %r' %
                           (got, upstream.peers, upstream.dates))
    if upstream.peers[-1] != '::ffff:' + address:
        raise RuntimeError('upstream peer is not the leased IPv4 address')


def resolver(answer):
    """Zero-TTL DNS answers let the next fetch observe refusal and recovery."""
    return netns.Dnsmasq(dns_port=53, extra=[
        '--no-resolv', '--no-hosts', '--address=/upstream.test/' + answer,
        '--dhcp-option=option:dns-server,' + hello.HOST_ADDR, '--log-queries'])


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
    if not re.search(r'dns  upstream\.test → ' + re.escape(hello.HOST_ADDR), lines):
        raise RuntimeError('missing fetch DNS event')


def main():
    image = sys.argv[1]
    arch = sys.argv[sys.argv.index('--arch') + 1]
    netns.reexec_in_netns()
    netns.setup_tap('tap0', hello.HOST_ADDR + '/24')
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='vtr-events-qemu-') as tmp:
        out = qemu_run.output_file()
        dns = resolver(hello.HOST_ADDR)
        upstream = Upstream(dual=True)
        guest = subprocess.Popen(hello.boot_command(image, arch, tmp), stdout=out,
                                 stderr=subprocess.STDOUT)
        try:
            leased = wait_for(out, guest, r'^address (192\.168\.100\.\d+) at ',
                              started + 45, 'lease')
            address = leased.group(1)
            wait_for(out, guest, r'ready: serving HTTP on http://', started + 50, 'HTTP listener')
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
            dns = resolver(hello.HOST_ADDR)
            fetch(address, upstream)
            wait_for(out, guest, r'(?:GET /fetch HTTP/1.1 200[\s\S]*?){4}',
                     time.monotonic() + 5, 'four completed successful fetch logs')
            lines = plain(out)
            for status, count in ((200, 4), (502, 2)):
                if len(re.findall(r'GET /fetch HTTP/1.1 %d ' % status, lines)) != count:
                    raise RuntimeError('fetch status %d not logged exactly %d times' %
                                       (status, count))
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
    print('events_qemu ok: %s, %.1f s' % (arch, time.monotonic() - started))


if __name__ == '__main__':
    main()
