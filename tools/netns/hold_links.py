#!/usr/bin/env python3
"""Runs a command while the kernel's lock of links is mostly held by somebody else:

    tools/netns/hold_links.py [--share 0.9] [--holders 16] [--links 20] [--limit 120] -- COMMAND...

Linux has one lock (rtnl) for every change of a link, an address or a route, in all network
namespaces together. On a full machine each change stands in line for it, now and then for tens of
milliseconds, and so does the kernel's own work after a change; a program or a test that looks
right after it has asked for one then sees the old state. This makes that common. In a network
namespace of its own 16 holders switch 20 links each on and off, all of them in one request, which
holds the lock for some 0.1 ms a link; each rests in between so that it has the lock, or stands in
line for it, for `--share` of the time. Many holders make a long line, and that finds more than one
who holds it long: a test that had looked too early failed in 5 of 10 runs beside 16, and in 1 of
14 beside a single holder of 100 links.

It slows the changes of links on the whole computer and nothing else, so it ends with the command,
and after `--limit` seconds in any case. Nothing outside its namespace changes. It first measures
how long a change of a link in another namespace takes, without and with the holders, and says so;
a kernel that has a lock for each namespace would show no difference.

Exit: the command's status; 2 when no namespace can be made or the holders do not work."""
import argparse
import os
import select
import socket
import statistics
import struct
import subprocess
import sys
import threading
import time

NEWLINK = 16
REQUEST_ACK, CREATE = 5, 0x600
IFNAME, LINKINFO, GROUP, KIND = 3, 18, 27, 1
UP = 1


def attribute(kind, data):
    size = 4 + len(data)
    return struct.pack('=HH', size, kind) + data + bytes(-size % 4)


class Links:
    """The links of one group in this process's network namespace, over netlink."""

    def __init__(self, group=1):
        self.group = attribute(GROUP, struct.pack('=I', group))
        self.socket = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, socket.NETLINK_ROUTE)
        self.socket.bind((0, 0))

    def ask(self, flags, index, up, attributes):
        """The seconds until the kernel has made the change."""
        body = struct.pack('=BxHiII', 0, 0, index, UP if up else 0, 0 if up is None else UP)
        body += attributes
        start = time.monotonic()
        self.socket.send(struct.pack('=IHHII', 16 + len(body), NEWLINK, REQUEST_ACK | flags, 1, 0)
                         + body)
        error, = struct.unpack('=i', self.socket.recv(65536)[16:20])
        if error:
            raise OSError(-error, os.strerror(-error))
        return time.monotonic() - start

    def add(self, name):
        self.ask(CREATE, 0, None, attribute(IFNAME, name.encode() + b'\0') + self.group +
                 attribute(LINKINFO, attribute(KIND, b'dummy\0')))

    def switch(self, up, index=0):
        """One link, or without an index the whole group while the lock is held once."""
        return self.ask(0, index, up, b'' if index else self.group)


def hold(share, holders, count, limit):
    """Holds the lock until the standard input ends; says when it begins, and what it did."""
    groups = [Links(n + 1) for n in range(holders)]
    for n, links in enumerate(groups):
        for i in range(count):
            links.add('held%d-%d' % (n, i))
    alone = statistics.median(groups[0].switch(i % 2 == 0) for i in range(6))
    ended, times = threading.Event(), [[] for _ in groups]

    def work(links, took):
        up = True
        while not ended.is_set():
            took.append(links.switch(up))
            up = not up
            ended.wait(took[-1] * (1 - share) / share)
    threads = [threading.Thread(target=work, args=both) for both in zip(groups, times)]
    start = time.monotonic()
    for t in threads:
        t.start()
    print('holds', flush=True)
    if not select.select([sys.stdin], [], [], limit)[0]:
        print('[note] the holders ended after their %g s, before the command' % limit,
              file=sys.stderr)
    ended.set()
    for t in threads:
        t.join()
    whole = time.monotonic() - start
    print('hold_links: %d holders, each with the lock or in line for it for %.0f%% of %.1f s, '
          '%.1f ms at a time once it has it' % (
              holders, 100 * sum(map(sum, times)) / whole / holders, whole, 1000 * alone),
          file=sys.stderr)


def probe(seconds):
    """Prints the ms that a change of a link takes here: the median, and one in ten."""
    links = Links()
    links.add('probe')
    index, took, up = socket.if_nametoindex('probe'), [], True
    end = time.monotonic() + seconds
    while len(took) < 10 or time.monotonic() < end:
        took.append(1000 * links.switch(up, index))
        up = not up
        time.sleep(0.002)
    print('%.2f %.2f' % (statistics.median(took), statistics.quantiles(took, n=10)[-1]))


def myself(*args, **kw):
    """This script in a network namespace of its own."""
    return subprocess.Popen(['unshare', '-Urn', sys.executable, os.path.abspath(__file__), *args],
                            stdout=subprocess.PIPE, text=True, **kw)


def measured():
    """The two numbers of a probe, or None."""
    with myself('--probe', '0.5') as p:
        return [float(w) for w in p.stdout.read().split()] or None


def main():
    words = sys.argv[1:]
    at = words.index('--') if '--' in words else len(words)
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--share', type=float, default=0.9)
    ap.add_argument('--holders', type=int, default=16)
    ap.add_argument('--links', type=int, default=20)
    ap.add_argument('--limit', type=float, default=120, metavar='SECONDS')
    ap.add_argument('--hold', action='store_true', help=argparse.SUPPRESS)
    ap.add_argument('--probe', type=float, help=argparse.SUPPRESS)
    a = ap.parse_args(words[:at])
    command = words[at + 1:]
    if not 0 < a.share <= 1 or a.links < 1 or a.holders < 1:
        ap.error('--share is over 0 and at most 1, --holders and --links at least 1')
    if a.probe:
        return probe(a.probe)
    if a.hold:
        return hold(a.share, a.holders, a.links, a.limit)
    if not command:
        ap.error('no command after --')
    before = measured()
    if before is None:
        print('hold_links: no namespace with a link can be made here, so the command did not run',
              file=sys.stderr)
        return 2
    with myself('--hold', '--share', str(a.share), '--holders', str(a.holders), '--links',
                str(a.links), '--limit', str(a.limit), stdin=subprocess.PIPE) as holder:
        if holder.stdout.readline() != 'holds\n':
            print('hold_links: the holders do not work here, so the command did not run',
                  file=sys.stderr)
            return 2
        now = measured() or before
        print('hold_links: a change of a link elsewhere takes %.2f ms, one in ten over %.2f ms '
              '(without the holders %.2f and %.2f)%s' % (
                  *now, *before, '' if now[1] > 3 * before[1] else
                  ': NO difference, this kernel may have a lock for each namespace'),
              file=sys.stderr, flush=True)
        try:
            status = subprocess.call(command)
        except OSError as e:
            print('hold_links: %s' % e, file=sys.stderr)
            status = 2
        holder.stdin.close()
    return status if status >= 0 else 128 - status


if __name__ == '__main__':
    sys.exit(main())
