#!/usr/bin/env python3
"""Multiqueue echo test (decision 0037).

usage: mq_echo_test.py <image> [--arch x86_64|aarch64] [--cores N]

Boots the image with N cores and an N-pair virtio-net device on a multiqueue tap in an
unprivileged namespace, sends UDP echo requests from many source ports (flows the tap
spreads over its queues by hash), and checks that every datagram comes back unchanged.
Then it stops the image (a datagram to port 9) and checks that every core echoed some:
each pair is served by its own core, with nothing moving packets between cores.
"""
import argparse
import os
import socket
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import netns  # noqa: E402
import qemu_run  # noqa: E402

HOST_ADDR = '192.168.100.1'
GUEST_ADDR = '192.168.100.2'
FLOWS = 64
ROUNDS = 5


def echo_round(socks, rnd, timeout):
    """One datagram on every flow; returns how many came back intact."""
    for i, s in enumerate(socks):
        s.sendto(b'vtr echo %d %d' % (rnd, i), (GUEST_ADDR, 7))
    good = 0
    deadline = time.monotonic() + timeout
    for i, s in enumerate(socks):
        s.settimeout(max(0.01, deadline - time.monotonic()))
        try:
            data, src = s.recvfrom(2048)
        except socket.timeout:
            continue
        if data == b'vtr echo %d %d' % (rnd, i) and src == (GUEST_ADDR, 7):
            good += 1
    return good


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--arch', default='x86_64')
    ap.add_argument('--cores', type=int, default=4)
    args = ap.parse_args()
    netns.reexec_in_netns()
    netns.setup_tap('tap0', HOST_ADDR + '/24', multicast=False, multi_queue=True)
    scale = 3 if args.arch == 'aarch64' else 1
    netdev = 'tap,id=n0,ifname=tap0,script=no,downscript=no,queues=%d' % args.cores
    if args.arch == 'x86_64':
        netdev += ',vhost=off'
    g = qemu_run.Guest(args.image, netdev, arch=args.arch, smp=args.cores, queues=args.cores)
    socks = []
    try:
        if not g.wait_for(r'mq echo ready on %d cores' % args.cores, 60 * scale):
            print('mq_echo_test: the image did not report every core ready')
            return 1
        for _ in range(FLOWS):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind((HOST_ADDR, 0))
            socks.append(s)
        total = 0
        for rnd in range(ROUNDS):
            # The first round also resolves the guest's address (ARP) and may lose
            # datagrams queued behind it; later rounds must be complete.
            good = echo_round(socks, rnd, 5 * scale)
            print('round %d: %d of %d echoed' % (rnd, good, FLOWS))
            if rnd > 0 and good != FLOWS:
                print('mq_echo_test: lost echoes')
                return 1
            total += good
        socks[0].sendto(b'stop', (GUEST_ADDR, 9))
        m = g.wait_for(r'mq echo: (\d+) echoed, (every core served|a core served nothing)',
                       20 * scale)
        if not m:
            print('mq_echo_test: no summary from the image')
            return 1
        status = g.wait_exit(20 * scale)
        if int(m.group(1)) != total:
            print('mq_echo_test: the image counted %s, the host received %d' % (m.group(1), total))
            return 1
        if m.group(2) != 'every core served' or status != qemu_run.SUCCESS:
            print('mq_echo_test: %s, exit status %s' % (m.group(2), status))
            return 1
        print('mq_echo_test: ok, %d echoed over %d cores' % (total, args.cores))
        return 0
    finally:
        for s in socks:
            s.close()
        g.kill()


if __name__ == '__main__':
    sys.exit(main())
