#!/usr/bin/env python3
"""hello-web's /now on the Linux web host when its resolver gets no answer for the NTP names
(ctest hello_web_now_linux); hello_web_linux covers the names answered. hello.cpp's web::ntp
asks for "time.local" and then "pool.ntp.org" (ntp_service's name_type), each AAAA then A
(dns::named_pool with web::ipv6). Two processes run at once in one unprivileged network
namespace, each in a mount namespace of its own whose /etc/resolv.conf names its own name
server (a DnsServer below, on lo):

- "refused": the server answers every question NXDOMAIN (RFC 1035 4.1.1, RCODE 3);
- "silent": the server answers time.local NXDOMAIN and never answers pool.ntp.org, so the
  resolver asks each of its questions twice (dns::config's attempts) and times out.

For each:
1. the process prints its serving line;
2. (silent) GET /now while the first lookup is in flight is 503 with Retry-After 1 (the lookup
   is due now) and no Date (the clock is unset);
3. /ntp shows the lookup failed ("lookups 1  failed 1  added 0") and the clock not
   synchronized, within DEADLINE_S;
4. GET /now is 503 with Retry-After the pool's next lookup, ntp::pool's min_retry
   (MIN_RETRY_S, a power of two as web's write_unavailable rounds), and no Date; GET / is
   still served, without Date;
5. the server saw the questions one lookup asks, in order, and NO_SPIN_S later no more: a
   failed lookup waits for the next, it is not retried at once;
6. SIGTERM: the process exits 0, its event log holding a warning line per failed question
   ("W dns  NAME: TEXT", event_log.hpp's describe), in order.

usage: now_linux_test.py BINARY
"""
import os
import re
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

TYPE_A, TYPE_AAAA = 1, 28
LOCAL, POOL = 'time.local', 'pool.ntp.org'  # hello.cpp's web::ntp names: change both
NXDOMAIN, TIMED_OUT = 'no such name', 'timed out'  # event_log.hpp's describe: change both
# A silent name costs dns::config's two rounds per family (2 s, then 4 s): 12 s.
DEADLINE_S = 25.0
NO_SPIN_S = 1.0
# ntp::pool's pool_config::min_retry (libraries/net/ntp/include/vtr/ntp/pool.hpp): change both.
MIN_RETRY_S = 64
# Each process's HTTPS port is its HTTP port plus this (hello_web serves both).
HTTPS_OFFSET = 363
# Each run: its name, its server's address (resolv.conf's), the names its server never
# answers, the port the process serves, the questions the server must see, and the event
# log's failure lines (name, text).
RUNS = [
    ('refused', '127.0.0.1', set(), 8080,
     [(LOCAL, TYPE_AAAA), (LOCAL, TYPE_A), (POOL, TYPE_AAAA), (POOL, TYPE_A)],
     [(LOCAL, NXDOMAIN), (LOCAL, NXDOMAIN), (POOL, NXDOMAIN), (POOL, NXDOMAIN)]),
    ('silent', '127.0.0.2', {POOL}, 8081,
     [(LOCAL, TYPE_AAAA), (LOCAL, TYPE_A), (POOL, TYPE_AAAA), (POOL, TYPE_AAAA), (POOL, TYPE_A),
      (POOL, TYPE_A)],
     [(LOCAL, NXDOMAIN), (LOCAL, NXDOMAIN), (POOL, TIMED_OUT), (POOL, TIMED_OUT)]),
]
# An event log line's time: the uptime (+S.mmm) until the clock is set (it never is here).
LOGGED = re.compile(r'^\+\d+\.\d{3} W dns  (\S+): (.*)$', re.M)


def question(msg):
    """The query's (name, type, end of its question), or None when `msg` is not a query of
    one question."""
    if len(msg) < 12 or msg[2] & 0x80 or struct.unpack('!H', msg[4:6])[0] != 1:
        return None
    labels, at = [], 12
    while at < len(msg) and msg[at] != 0:
        size = msg[at]
        labels.append(msg[at + 1:at + 1 + size].decode('ascii', 'replace'))
        at += 1 + size
    if at + 5 > len(msg):
        return None
    return '.'.join(labels), struct.unpack('!H', msg[at + 1:at + 3])[0], at + 5


class DnsServer:
    """A name server on `addr` port 53 that never answers the names in `silent` and answers
    every other question NXDOMAIN; questions() lists each (name, type) in arrival order."""

    def __init__(self, addr, silent):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((addr, 53))
        self.silent = silent
        self.asked = []
        self.lock = threading.Lock()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while True:
            try:
                msg, peer = self.sock.recvfrom(512)
            except OSError:
                return
            q = question(msg)
            if q is None:
                continue
            with self.lock:
                self.asked.append((q[0], q[1]))
            if q[0] not in self.silent:
                # The ID; QR, the query's opcode and RD, RA, RCODE 3; the question back.
                flags = 0x8000 | (struct.unpack('!H', msg[2:4])[0] & 0x7900) | 0x0080 | 3
                self.sock.sendto(msg[:2] + struct.pack('!HHHHH', flags, 1, 0, 0, 0) +
                                 msg[12:q[2]], peer)

    def questions(self):
        with self.lock:
            return list(self.asked)

    def stop(self):
        self.sock.close()


def get(port, path):
    """(status, body, Retry-After, Date) of GET `path` on 127.0.0.1:`port`."""
    request = urllib.request.Request('http://127.0.0.1:%d%s' % (port, path))
    try:
        with urllib.request.urlopen(request, timeout=5) as response:
            return (response.status, response.read().decode(), response.headers['Retry-After'],
                    response.headers['Date'])
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(), e.headers['Retry-After'], e.headers['Date']


def start(binary, tmp, name, addr, port):
    """The process in a mount namespace of its own whose /etc/resolv.conf names `addr`, once it
    printed its serving line; raises otherwise."""
    conf = os.path.join(tmp, name + '.conf')
    with open(conf, 'w') as f:
        f.write('nameserver %s\n' % addr)
    proc = subprocess.Popen(
        ['unshare', '--mount', '--propagation', 'private', 'sh', '-c',
         'mount --bind "$0" /etc/resolv.conf && exec "$@"', conf, binary, '--port', str(port),
         '--https-port', str(port + HTTPS_OFFSET)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    wanted = 'serving on http://127.0.0.1:%d/' % port
    seen = []
    while wanted not in seen and len(seen) < 8:
        line = proc.stdout.readline()
        if not line:
            break
        seen.append(line.strip())
    if wanted not in seen:
        proc.kill()
        proc.wait()
        raise RuntimeError('output %r, wanted %r; stderr %r' %
                           (seen, wanted, proc.stderr.read()[-1000:]))
    return proc


def unavailable_problem(got, retry, when):
    """Why `got` (get's) is not 503 with Retry-After `retry` and no Date, or None."""
    status, body, after, date = got
    if status != 503 or after != str(retry) or date is not None:
        return ('GET /now %s: %r (Retry-After %r, Date %r), wanted 503 with Retry-After %d, '
                'no Date' % (when, (status, body), after, date, retry))
    return None


def wait_failed(port):
    """/ntp once it shows the lookup failed; raises after DEADLINE_S."""
    deadline = time.monotonic() + DEADLINE_S
    while True:
        status, page, _, _ = get(port, '/ntp')
        if status == 200 and '\nlookups 1  failed 1  added 0  ' in page:
            return page
        if status != 200 or time.monotonic() > deadline:
            raise RuntimeError('GET /ntp: %r, wanted the failed lookup within %d s' %
                               ((status, page), DEADLINE_S))
        time.sleep(0.25)


def check_run(run, server, proc):
    """Steps 2 to 5 for one run: why it is wrong, or None."""
    name, _, silent, port, wanted, _ = run
    if silent:
        problem = unavailable_problem(get(port, '/now'), 1, 'during the lookup')
        if problem:
            return problem
    page = wait_failed(port)
    if not re.search(r'^synchronized no ', page, re.M):
        return 'GET /ntp after the failed lookup: %r, wanted "synchronized no"' % page
    problem = unavailable_problem(get(port, '/now'), MIN_RETRY_S, 'after the failed lookup')
    if problem:
        return problem
    status, body, _, date = get(port, '/')
    if status != 200 or body != 'Hello from vtr!\n' or date is not None:
        return 'GET /: %r (Date %r), wanted 200, the greeting, no Date' % ((status, body), date)
    seen = len(server.questions())
    time.sleep(NO_SPIN_S)
    asked = server.questions()
    if len(asked) != seen or asked != wanted:
        return 'the name server saw %r, %d after the failure; wanted %r' % (asked, seen, wanted)
    if proc.poll() is not None:
        return 'the process exited (%r)' % proc.returncode
    print('now_linux (%s): GET /now 503%s Retry-After %d after the failed lookup; %d '
          'questions, then none for %.0f s' %
          (name, ' Retry-After 1 during the lookup, then' if silent else '', MIN_RETRY_S,
           len(asked), NO_SPIN_S))
    return None


def stop_problem(run, proc):
    """SIGTERM, then why the exit or the event log is wrong (step 6), or None."""
    name, logged_wanted = run[0], run[5]
    proc.send_signal(signal.SIGTERM)
    try:
        code = proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        return 'no exit 10 s after SIGTERM'
    if code != 0:
        return 'exit status %d after SIGTERM, wanted 0' % code
    logged = proc.stderr.read()
    if LOGGED.findall(logged) != logged_wanted:
        return 'the event log %r, wanted the warnings %r' % (logged[-2000:], logged_wanted)
    print('now_linux (%s): exit 0; the event log warns %r' % (name, logged_wanted))
    return None


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    tmp = tempfile.mkdtemp(prefix='vtr-now-linux-')
    servers = [DnsServer(run[1], run[2]) for run in RUNS]
    procs = []
    problems = [None] * len(RUNS)
    try:
        for run in RUNS:
            try:
                procs.append(start(binary, tmp, run[0], run[1], run[3]))
            except RuntimeError as e:
                raise RuntimeError('%s: %s' % (run[0], e)) from e

        def check(i):
            try:
                problems[i] = check_run(RUNS[i], servers[i], procs[i])
            except (RuntimeError, OSError) as e:
                problems[i] = str(e)
            if problems[i] is None:
                problems[i] = stop_problem(RUNS[i], procs[i])
        threads = [threading.Thread(target=check, args=(i,)) for i in range(len(RUNS))]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
    except RuntimeError as e:
        problems.append(str(e))
    finally:
        for proc in procs:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        for server in servers:
            server.stop()
    failed = ['%s: %s' % (RUNS[i][0] if i < len(RUNS) else 'start', p)
              for i, p in enumerate(problems) if p]
    if failed:
        sys.exit('now_linux FAILED: ' + '; '.join(failed))
    print('now_linux ok')


if __name__ == '__main__':
    main()
