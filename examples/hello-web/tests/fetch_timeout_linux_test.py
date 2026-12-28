#!/usr/bin/env python3
"""The Linux host's --dns-timeout-ms on the fetcher's resolver (ctest
hello_web_fetch_timeout_linux): hello_web_events (tests/events_app.cpp; its /fetch gets
upstream.test through the host's fetcher, 502 when the fetch fails) in an unprivileged
network namespace with its own mounts, /etc/resolv.conf naming a name server on 127.0.0.1
that never answers. Without web::ipv6 the fetch asks A alone.

1. the process, with --dns-timeout-ms TIMEOUT_MS, prints its serving line;
2. GET /fetch is 502 within ANSWERED_WITHIN_S: the lookup's three rounds wait TIMEOUT_MS
   and twice it two times (dns::config's attempts), where the shipped 2 s timeout would
   take 10 s;
3. the server saw upstream.test's A question three times, the second a round's wait after
   the first (within ROUND_SLACK_S of TIMEOUT_MS);
4. SIGTERM: the process exits 0, its event log holding the lookup's end, "W dns  x #N
   (500 ms) A upstream.test: timed out".

usage: fetch_timeout_linux_test.py BINARY
"""
import os
import re
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
sys.path.insert(0, HERE)
import log_lines  # noqa: E402
import netns  # noqa: E402
import run_dir  # noqa: E402

TYPE_A = 1
NAME = 'upstream.test'  # events_app.cpp's fetch: change both
TIMEOUT_MS = 100
# Five waits of TIMEOUT_MS (0.5 s) and the request; the default's would be 10 s.
ANSWERED_WITHIN_S = 2.0
ROUND_SLACK_S = 0.25
# event_log.hpp's describe of dns::status::timed_out (change both): the lookup's end,
# undecorated (log_lines.py), with its time.
LOGGED = re.compile(r'^(?:\+\d+\.\d{3}|\d{2}:\d{2}:\d{2}\.\d{3}) W dns  A upstream\.test: '
                    r'timed out ' + log_lines.ELAPSED + '$', re.M)


class SilentServer:
    """A name server on 127.0.0.1 port 53 that never answers; questions() lists each
    (name, type, arrival time)."""

    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(('127.0.0.1', 53))
        self.asked = []
        self.lock = threading.Lock()
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        while True:
            try:
                msg = self.sock.recv(512)
            except OSError:
                return
            if len(msg) < 12 or msg[2] & 0x80:
                continue
            labels, at = [], 12
            while at < len(msg) and msg[at] != 0:
                labels.append(msg[at + 1:at + 1 + msg[at]].decode('ascii', 'replace'))
                at += 1 + msg[at]
            if at + 3 > len(msg):
                continue
            with self.lock:
                self.asked.append(('.'.join(labels), struct.unpack('!H', msg[at + 1:at + 3])[0],
                                   time.monotonic()))

    def questions(self):
        with self.lock:
            return list(self.asked)

    def stop(self):
        self.sock.close()


def check(binary, server):
    """Steps 1 to 4: why they fail, or None."""
    proc = subprocess.Popen([binary, '--port', '8080', '--https-port', '8443',
                             '--dns-timeout-ms', str(TIMEOUT_MS)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        seen = []
        while 'serving on http://127.0.0.1:8080/' not in seen and len(seen) < 8:
            line = proc.stdout.readline()
            if not line:
                break
            seen.append(line.strip())
        if 'serving on http://127.0.0.1:8080/' not in seen:
            return 'output %r; stderr %r' % (seen, proc.stderr.read()[-1000:])
        started = time.monotonic()
        try:
            with urllib.request.urlopen('http://127.0.0.1:8080/fetch', timeout=15) as response:
                status = response.status
        except urllib.error.HTTPError as e:
            status = e.code
        took = time.monotonic() - started
        if status != 502 or took > ANSWERED_WITHIN_S:
            return 'GET /fetch: %d after %.2f s, wanted 502 within %.1f s' % (
                status, took, ANSWERED_WITHIN_S)
        asked = server.questions()
        if [(q[0], q[1]) for q in asked] != [(NAME, TYPE_A)] * 3:
            return 'the name server saw %r, wanted %s A three times' % (asked, NAME)
        gap = asked[1][2] - asked[0][2]
        if abs(gap - TIMEOUT_MS / 1000) > ROUND_SLACK_S:
            return 'the second question came %.3f s after the first, wanted %.3f s' % (
                gap, TIMEOUT_MS / 1000)
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=10)
        logged = proc.stderr.read()
        if code != 0 or len(LOGGED.findall(log_lines.undecorated(logged))) != 1:
            return 'exit %d after SIGTERM, event log %r; wanted 0 and one timed-out line' % (
                code, logged[-2000:])
        print('fetch_timeout_linux: GET /fetch 502 after %.2f s; three questions, the second '
              '%.3f s after the first; exit 0' % (took, gap))
        return None
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    tmp = run_dir.make('fetch-timeout')
    conf = os.path.join(tmp, 'resolv.conf')
    with open(conf, 'w') as f:
        f.write('nameserver 127.0.0.1\n')
    netns.sh('mount', '--bind', conf, '/etc/resolv.conf')
    server = SilentServer()
    try:
        problem = check(binary, server)
    finally:
        server.stop()
    if problem:
        sys.exit('fetch_timeout_linux FAILED: ' + problem)
    print('fetch_timeout_linux ok')


if __name__ == '__main__':
    main()
