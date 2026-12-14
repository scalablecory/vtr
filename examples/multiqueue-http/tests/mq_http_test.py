#!/usr/bin/env python3
"""Per-core stacks with flow steering on QEMU (phase 9).

usage: mq_http_test.py <image> [--arch x86_64|aarch64] [--cores N] [--queues Q]

Boots the image with N cores and a Q-pair virtio-net device (Q = N unless given) on a
multiqueue tap in an unprivileged namespace. With more pairs than cores, the image must
use only as many pairs as cores (review P9D-1: the host spreads flows over every pair the
guest enables, and an unstarted pair has no buffers, so its flows were lost); the fetches
below, every one of which must be answered, are what show it. Every core runs its own
stack with the one address
192.168.100.2. The host:
  - listens on port 7000, where each core connects once and says its index (a flow a
    core opened, which must come back to it);
  - fetches the page over many connections, each answered by some core ("hello from
    core N"), and requires every core to have answered some (a 503 from a core over its
    connection limit is retried after its Retry-After; it must arrive whole, with a
    clean close, not a reset);
  - loads it with wrk (keep-alive connections) when wrk is installed, with no errors;
  - stops the image (a datagram to port 9) and checks its summary: every core served,
    reported in, the image served at least what the host counted, and it sent no reset
    beyond one per wrk connection (wrk aborts them when its run ends).
"""
import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'test-runner'))
import netns  # noqa: E402
import qemu_run  # noqa: E402

HOST_ADDR = '192.168.100.1'
GUEST_ADDR = '192.168.100.2'
FETCHES = 96
FETCH_TIMEOUT = 5  # times 3 on AArch64 (TCG); set in main


def listen_reports(sock, heard):
    while True:
        try:
            c, _ = sock.accept()
        except OSError:
            return
        with c:
            c.settimeout(5)
            try:
                b = c.recv(16)
            except OSError:
                continue
            if len(b) == 1 and b[0:1].isdigit():
                heard.append(int(b))


rejections = []  # fetches answered 503 (a core over its connection limit), then retried


def fetch_once():
    data = b''
    try:
        with socket.create_connection((GUEST_ADDR, 80), timeout=FETCH_TIMEOUT) as s:
            s.sendall(b'GET / HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n')
            while True:
                b = s.recv(4096)
                if not b:
                    break
                data += b
    except OSError as e:
        # Not the exception's text: "timed out" reads as a hung run to tools/mutate.py.
        print('fetch: no answer (%s) after %d bytes' % (type(e).__name__, len(data)))
        return None
    return data


def fetch(_):
    # 32 fetches at once may put more than a core's 16 connections on one core (the flow
    # hash is not a balancer): that core answers 503 with Retry-After and closes cleanly
    # (no reset), and the fetch tries again, as a client honouring Retry-After does.
    for _ in range(5):
        data = fetch_once()
        if data is None:
            return None
        if not data.startswith(b'HTTP/1.1 503'):
            break
        rejections.append(1)
        time.sleep(1)
    m = re.search(rb'\r\n\r\nhello from core (\d+)\n$', data)
    if not m or not data.startswith(b'HTTP/1.1 200'):
        # What the failed fetch got (a 503 on every try, an empty or cut-off answer), so
        # a failure under load says which it was.
        print('fetch: unexpected answer of %d bytes: %r' % (len(data), data[:120]))
        return None
    return int(m.group(1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--arch', default='x86_64')
    ap.add_argument('--cores', type=int, default=4)
    ap.add_argument('--queues', type=int, default=0)
    args = ap.parse_args()
    queues = args.queues or args.cores
    netns.reexec_in_netns()
    netns.setup_tap('tap0', HOST_ADDR + '/24', multicast=False, multi_queue=True)
    scale = 3 if args.arch == 'aarch64' else 1
    global FETCH_TIMEOUT
    FETCH_TIMEOUT *= scale
    reports = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    reports.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    reports.bind((HOST_ADDR, 7000))
    reports.listen(16)
    heard = []
    threading.Thread(target=listen_reports, args=(reports, heard), daemon=True).start()
    netdev = 'tap,id=n0,ifname=tap0,script=no,downscript=no,queues=%d' % queues
    if args.arch == 'x86_64':
        netdev += ',vhost=off'
    g = qemu_run.Guest(args.image, netdev, arch=args.arch, smp=args.cores, queues=queues)
    try:
        started = g.wait_for(r'mq http: (\d+) queue pairs, (\d+) cores, (\d+) started', 60 * scale)
        if not started or int(started.group(1)) != min(args.cores, queues):
            print('mq_http_test: the image uses %s queue pairs, not %d' % (
                started.group(1) if started else '?', min(args.cores, queues)))
            return 1
        if not g.wait_for(r'mq http ready on %d cores' % args.cores, 60 * scale):
            print('mq_http_test: the image did not report every core ready')
            return 1
        deadline = time.time() + 20 * scale
        while len(heard) < args.cores and time.time() < deadline:
            time.sleep(0.1)
        if sorted(heard) != list(range(args.cores)):
            print('mq_http_test: reports from cores %r' % sorted(heard))
            return 1
        with ThreadPoolExecutor(max_workers=32) as pool:
            answers = list(pool.map(fetch, range(FETCHES)))
        per_core = [answers.count(i) for i in range(args.cores)]
        print('fetches: %d of %d answered, per core %r, %d answered 503 and retried' % (
            sum(per_core), FETCHES, per_core, len(rejections)))
        if None in answers or sum(per_core) != FETCHES:
            print('mq_http_test: a fetch failed')
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.sendto(b'stop', (GUEST_ADDR, 9))  # for the image's counts
            g.wait_for(r'mq http: \d+ served', 20 * scale)
            return 1
        if 0 in per_core:
            print('mq_http_test: a core answered nothing')
            return 1
        wrk_requests = 0
        if shutil.which('wrk'):
            r = subprocess.run(['wrk', '-t2', '-c16', '-d3s', 'http://%s/' % GUEST_ADDR],
                               capture_output=True, text=True, timeout=60)
            total = re.search(r'(\d+) requests in', r.stdout)
            errors = re.search(r'Socket errors|Non-2xx', r.stdout)
            rps = re.search(r'Requests/sec:\s+([\d.]+)', r.stdout)
            if r.returncode != 0 or not total or errors:
                print('mq_http_test: wrk: %s %s' % (r.stdout, r.stderr))
                return 1
            wrk_requests = int(total.group(1))
            print('wrk 16 connections 3 s: %d requests, %s req/s' % (
                wrk_requests, rps.group(1) if rps else '?'))
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.sendto(b'stop', (GUEST_ADDR, 9))
        m = g.wait_for(r'mq http: (\d+) served, (\d+) forwarded, (\d+) resets, '
                       r'(every core served|a core failed)', 20 * scale)
        if not m:
            print('mq_http_test: no summary from the image')
            return 1
        status = g.wait_exit(20 * scale)  # the per-core lines are in the echoed console
        if int(m.group(1)) < FETCHES + wrk_requests:
            print('mq_http_test: the image served %s, the host counted %d' % (
                m.group(1), FETCHES + wrk_requests))
            return 1
        if m.group(4) != 'every core served' or status != qemu_run.SUCCESS:
            print('mq_http_test: %s, exit status %s' % (m.group(4), status))
            return 1
        # A core answering a segment of a flow it does not own sends a reset. The fetches
        # and reports draw none; wrk, which aborts its 16 connections when its run ends
        # (a segment of the guest's then finds the connection gone at the host and the
        # host's reset, or the host's final ACK finds it gone at the guest), draws at
        # most one per connection.
        allowed = 16 if wrk_requests else 0
        if int(m.group(3)) > allowed:
            print('mq_http_test: %s resets (at most %d allowed)' % (m.group(3), allowed))
            return 1
        print('mq_http_test: ok, %s served over %d cores, %s frames handed to their owner' % (
            m.group(1), args.cores, m.group(2)))
        return 0
    finally:
        reports.close()
        g.kill()


if __name__ == '__main__':
    sys.exit(main())
