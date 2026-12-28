#!/usr/bin/env python3
"""hello-web's /now on the Linux web host when its resolver gets no answer, a failure or a
late answer for the NTP names (ctest hello_web_now_linux); hello_web_linux covers the names
answered at once. hello.cpp's web::ntp asks for "time.home.arpa" and then "pool.ntp.org"
(ntp_service's name_type), each AAAA then A (dns::named_pool with web::ipv6). Five processes
run at once in one unprivileged network namespace, each in a mount namespace of its own
whose /etc/resolv.conf names its own name server (a DnsServer below, on lo), which answers
time.home.arpa NXDOMAIN and pool.ntp.org as the run says:

- "nxdomain": NXDOMAIN (RFC 1035 4.1.1, RCODE 3), with --dns-timeout-ms 60000 (the most
  the option takes; the answers come at once);
- "servfail" and "refused": SERVFAIL (RCODE 2) and REFUSED (RCODE 5), which the resolver
  takes as the server failing: each question asked once, since the only server would say the
  same again;
- "silent": never;
- "late": each answer LATE_FACTOR times the first round's wait after its question, so the
  answer to the first packet comes after the second was sent, and counts: AAAA no records
  (NOERROR, nothing), A 127.0.0.1.

Every run but "nxdomain" passes --dns-timeout-ms TIMEOUT_MS (the host's option for the NTP
part's resolver, dns::config::timeout), so an unanswered question costs 5 * TIMEOUT_MS, not
the default's 10 s. For each:
1. the process prints its serving line;
2. (silent) GET /now once the server has the first pool.ntp.org question, while the lookup
   is in flight, is 503 with Retry-After 1 (the lookup is due now) and no Date (the clock
   is unset);
3. /ntp shows the lookup ended within DEADLINE_S: failed ("lookups 1  failed 1  added 0")
   and the clock not synchronized, or (late) added ("lookups 1  failed 0  added 1") with
   the source 127.0.0.1:123;
4. a failed lookup: GET /now is 503 with Retry-After the pool's next lookup, ntp::pool's
   min_retry (MIN_RETRY_S, a power of two as web's write_unavailable rounds), and no Date;
   late: 503 (no NTP server answers) with no Date; GET / is still served, without Date;
5. the server saw the questions one lookup asks, in order, and NO_SPIN_S later no more: a
   failed lookup waits for the next, it is not retried at once;
6. SIGTERM: the process exits 0, its event log holding a warning line per failed question
   ("W dns  NAME: TEXT", event_log.hpp's describe), in order, and (late) the answers.

Before them, --dns-timeout-ms refuses values out of its range (exit 2, its message).

usage: now_linux_test.py BINARY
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

TYPE_A, TYPE_AAAA = 1, 28
LOCAL, POOL = 'time.home.arpa', 'pool.ntp.org'  # hello.cpp's web::ntp names: change both
# event_log.hpp's describe: change both.
NXDOMAIN, TIMED_OUT, FAILED = 'no such name', 'timed out', 'server failure'
NO_DATA = 'no records of the type'
# The first round's wait (--dns-timeout-ms); a question no one answers costs five times it.
TIMEOUT_MS = 250
LATE_FACTOR = 1.5  # between 1 and 3: after the first round, within the second
# The whole lookup takes under 3 s here; the shipped 2 s timeout would take 20 s.
DEADLINE_S = 6.0
NO_SPIN_S = 0.5
# ntp::pool's pool_config::min_retry (libraries/net/ntp/include/vtr/ntp/pool.hpp): change both.
MIN_RETRY_S = 64
# Each process's HTTPS port is its HTTP port plus this (hello_web serves both).
HTTPS_OFFSET = 363
# --dns-timeout-ms values linux_options.hpp's parse_timeout_ms refuses (10 to 60000).
REFUSED_TIMEOUTS = ['9', '60001', '100000', 'abc', '']

LOOKED_UP = [(LOCAL, TYPE_AAAA), (LOCAL, TYPE_A)]
ONCE = LOOKED_UP + [(POOL, TYPE_AAAA), (POOL, TYPE_A)]
TWICE = LOOKED_UP + [(POOL, TYPE_AAAA)] * 2 + [(POOL, TYPE_A)] * 2
THRICE = LOOKED_UP + [(POOL, TYPE_AAAA)] * 3 + [(POOL, TYPE_A)] * 3
LOCAL_FAILED = [('W', LOCAL, NXDOMAIN), ('W', LOCAL, NXDOMAIN)]
# Each run: its name, its server's address (resolv.conf's), what the server does with
# pool.ntp.org, the port the process serves, its --dns-timeout-ms, the questions the
# server must see, and the event log's dns lines (level, name, text).
RUNS = [
    ('nxdomain', '127.0.0.1', 'nxdomain', 8080, 60000, ONCE,
     LOCAL_FAILED + [('W', POOL, NXDOMAIN), ('W', POOL, NXDOMAIN)]),
    ('servfail', '127.0.0.2', 'servfail', 8081, TIMEOUT_MS, ONCE,
     LOCAL_FAILED + [('W', POOL, FAILED), ('W', POOL, FAILED)]),
    ('refused', '127.0.0.3', 'refused', 8082, TIMEOUT_MS, ONCE,
     LOCAL_FAILED + [('W', POOL, FAILED), ('W', POOL, FAILED)]),
    ('silent', '127.0.0.4', 'silent', 8083, TIMEOUT_MS, THRICE,
     LOCAL_FAILED + [('W', POOL, TIMED_OUT), ('W', POOL, TIMED_OUT)]),
    ('late', '127.0.0.5', 'late', 8084, TIMEOUT_MS, TWICE,
     LOCAL_FAILED + [('I', POOL, NO_DATA), ('I', POOL, '→ 127.0.0.1')]),
]
RCODES = {'nxdomain': 3, 'servfail': 2, 'refused': 5}
# An event log dns lookup's end, undecorated (log_lines.py): the uptime (+S.mmm; the clock
# is never set here), the level, "TYPE NAME: TEXT" or "TYPE NAME → ADDRESS" (the type, A or
# AAAA, left out of the match), and the lookup's time. A lookup's start (`>`) is not one.
LOGGED = re.compile(r'^\+\d+\.\d{3} ([A-Z]) dns  (?![>~] )(?:AAAA|A) ([^\s:]+):? (.*) ' +
                    log_lines.ELAPSED + '$', re.M)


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


def reply(msg, end, rcode, answer=None):
    """A response to `msg` (its question ends at `end`): the ID; QR, the query's opcode and
    RD, RA; `rcode`; the question back, and `answer` (an A record's address) if given."""
    flags = 0x8000 | (struct.unpack('!H', msg[2:4])[0] & 0x7900) | 0x0080 | rcode
    out = msg[:2] + struct.pack('!HHHHH', flags, 1, 1 if answer else 0, 0, 0) + msg[12:end]
    if answer:
        out += struct.pack('!HHHLH', 0xc00c, TYPE_A, 1, 60, 4) + socket.inet_aton(answer)
    return out


class DnsServer:
    """A name server on `addr` port 53 that answers time.home.arpa NXDOMAIN and pool.ntp.org as
    `pool` says (RUNS); questions() lists each (name, type) in arrival order, and
    pool_asked is set at the first pool.ntp.org question."""

    def __init__(self, addr, pool):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((addr, 53))
        self.pool = pool
        self.asked = []
        self.pool_asked = threading.Event()
        self.lock = threading.Lock()
        self.timers = []
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _send(self, data, peer):
        try:
            self.sock.sendto(data, peer)
        except OSError:
            pass  # stopped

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
            if q[0] != POOL:
                self._send(reply(msg, q[2], 3), peer)
                continue
            self.pool_asked.set()
            if self.pool in RCODES:
                self._send(reply(msg, q[2], RCODES[self.pool]), peer)
            elif self.pool == 'late':
                answer = '127.0.0.1' if q[1] == TYPE_A else None
                timer = threading.Timer(TIMEOUT_MS * LATE_FACTOR / 1000, self._send,
                                        (reply(msg, q[2], 0, answer), peer))
                timer.start()
                self.timers.append(timer)

    def questions(self):
        with self.lock:
            return list(self.asked)

    def stop(self):
        for timer in self.timers:
            timer.cancel()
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


def check_timeout_option(binary):
    """Why --dns-timeout-ms does not refuse REFUSED_TIMEOUTS, or None."""
    for bad in REFUSED_TIMEOUTS:
        run = subprocess.run([binary, '--dns-timeout-ms', bad], capture_output=True, text=True,
                             timeout=10, check=False)
        wanted = '--dns-timeout-ms: not a timeout (10 to 60000 ms): %s\n' % bad
        if run.returncode != 2 or run.stderr != wanted or run.stdout:
            return '--dns-timeout-ms %r: exit %d, stdout %r, stderr %r; wanted 2 and %r' % (
                bad, run.returncode, run.stdout[-500:], run.stderr[-500:], wanted)
    print('now_linux: --dns-timeout-ms refuses %r' % REFUSED_TIMEOUTS)
    return None


def start(binary, tmp, run):
    """The process in a mount namespace of its own whose /etc/resolv.conf names the run's
    server, once it printed its serving line; raises otherwise."""
    name, addr, _, port, timeout_ms = run[:5]
    conf = os.path.join(tmp, name + '.conf')
    with open(conf, 'w') as f:
        f.write('nameserver %s\n' % addr)
    proc = subprocess.Popen(
        ['unshare', '--mount', '--propagation', 'private', 'sh', '-c',
         'mount --bind "$0" /etc/resolv.conf && exec "$@"', conf, binary, '--port', str(port),
         '--https-port', str(port + HTTPS_OFFSET), '--dns-timeout-ms', str(timeout_ms)],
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
    """Why `got` (get's) is not 503 with Retry-After `retry` (None: any) and no Date, or
    None."""
    status, body, after, date = got
    if status != 503 or date is not None or after is None or (
            retry is not None and after != str(retry)):
        return ('GET /now %s: %r (Retry-After %r, Date %r), wanted 503 with Retry-After %s, '
                'no Date' % (when, (status, body), after, date, retry))
    return None


def wait_ended(port, line):
    """/ntp once it holds `line` (the lookup's end); raises after DEADLINE_S."""
    deadline = time.monotonic() + DEADLINE_S
    while True:
        status, page, _, _ = get(port, '/ntp')
        if status == 200 and line in page:
            return page
        if status != 200 or time.monotonic() > deadline:
            raise RuntimeError('GET /ntp: %r, wanted %r within %d s' %
                               ((status, page), line, DEADLINE_S))
        time.sleep(0.1)


def check_run(run, server, proc):
    """Steps 2 to 5 for one run: why it is wrong, or None."""
    name, _, pool, port, _, wanted, _ = run
    started = time.monotonic()
    if pool == 'silent':
        if not server.pool_asked.wait(DEADLINE_S):
            return 'no pool.ntp.org question within %d s' % DEADLINE_S
        problem = unavailable_problem(get(port, '/now'), 1, 'during the lookup')
        if problem:
            return problem
    if pool == 'late':
        page = wait_ended(port, '\nlookups 1  failed 0  added 1  ')
        if '\n127.0.0.1:123 ' not in page:
            return 'GET /ntp after the late answer: %r, wanted the source 127.0.0.1:123' % page
        retry = None  # the new source's first poll's
    else:
        page = wait_ended(port, '\nlookups 1  failed 1  added 0  ')
        retry = MIN_RETRY_S
    took = time.monotonic() - started
    if not re.search(r'^synchronized no ', page, re.M):
        return 'GET /ntp after the lookup: %r, wanted "synchronized no"' % page
    problem = unavailable_problem(get(port, '/now'), retry, 'after the lookup')
    if problem:
        return problem
    status, body, _, date = get(port, '/')
    if status != 200 or body != 'Hello from vtr!\n' or date is not None:
        return 'GET /: %r (Date %r), wanted 200, the greeting, no Date' % ((status, body), date)
    seen = len(server.questions())
    time.sleep(NO_SPIN_S)
    asked = server.questions()
    if len(asked) != seen or asked != wanted:
        return 'the name server saw %r, %d after the lookup; wanted %r' % (asked, seen, wanted)
    if proc.poll() is not None:
        return 'the process exited (%r)' % proc.returncode
    print('now_linux (%s): the lookup %s within %.1f s; GET /now 503%s; %d questions, then '
          'none for %.1f s' % (name, 'added 127.0.0.1' if pool == 'late' else 'failed', took,
                               ' Retry-After %d' % retry if retry else '', len(asked),
                               NO_SPIN_S))
    return None


def stop_problem(run, proc):
    """SIGTERM, then why the exit or the event log is wrong (step 6), or None."""
    name, logged_wanted = run[0], run[6]
    proc.send_signal(signal.SIGTERM)
    try:
        code = proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        return 'no exit 10 s after SIGTERM'
    if code != 0:
        return 'exit status %d after SIGTERM, wanted 0' % code
    logged = proc.stderr.read()
    if LOGGED.findall(log_lines.undecorated(logged)) != logged_wanted:
        return 'the event log %r, wanted the dns lines %r' % (logged[-2000:], logged_wanted)
    print('now_linux (%s): exit 0; the event log %r' % (name, logged_wanted))
    return None


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns(mount=True)
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    option_problem = check_timeout_option(binary)
    if option_problem:
        sys.exit('now_linux FAILED: ' + option_problem)
    tmp = run_dir.make('now-linux')
    servers = [DnsServer(run[1], run[2]) for run in RUNS]
    procs = []
    problems = [None] * len(RUNS)
    try:
        for run in RUNS:
            try:
                procs.append(start(binary, tmp, run))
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
