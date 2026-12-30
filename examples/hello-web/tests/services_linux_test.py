#!/usr/bin/env python3
"""The Linux host's parts for web::test_services and web::mdns (ctest
hello_web_services_linux), on tests/services_app.cpp in an unprivileged network namespace
with a dummy eth0 (ADDR/24), a dummy eth1 holding the multicast route (so what reaches eth0
was sent by the interface the host chose, not by the route), and no default route. In
order:

1. the process serves: its serving line, and on stderr the mDNS part's notice that there is
   no default route, so vtr.local waits for an interface (a notice, not a refusal);
2. discard (port 9) takes DISCARDED bytes and sends none back, closing at the client's end;
3. chargen (port 19) sends RFC 864's lines (72 printable characters each, every line one
   character on from the one before, CRLF), CHARGEN_LINES of them checked;
4. web::connection_limit{LIMIT} on the plain server: with LIMIT idle connections to 8080
   held, the next is answered 503; once one closes, a request is served;
5. SIGTERM: the process exits 0;
6. with --interface nosuch0, the notice names that interface instead, and it serves;
7. with --interface eth0, vtr.local is announced with ADDR, and dig asking the responder by
   unicast from ADDR (on its subnet: RFC 6762 5.5, 11) gets ADDR; eth0 goes down for
   DOWN_FOR seconds and up again
   (its address kept), and the name is probed and announced again within ANNOUNCED_WITHIN
   seconds of the link's return (RFC 6762 13);
8. without CAP_NET_BIND_SERVICE (setpriv drops it from the bounding set), the process
   refuses to start: exit status 1, the refusal line for port 9 on stderr, no serving line;
9. with a hard RLIMIT_NOFILE that holds too few descriptors for LIMIT connections, exit
   status 2, naming web::connection_limit and how many they need.

usage: services_linux_test.py BINARY
"""
import os
import re
import resource
import signal
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

ADDR = '192.168.100.1'
OTHER = '192.168.101.1'  # eth1's, where the namespace's 224.0.0.0/4 route goes
# The probes and the first announcement take about a second (RFC 6762 8.1, 8.3).
ANNOUNCED_WITHIN = 5.0
DOWN_FOR = 3.0  # how long eth0 stays down
DISCARDED = 1 << 20
LIMIT = 2  # services_app.cpp's web::connection_limit: change both
CHARGEN_LINES = 200
SERVING = 'serving on http://127.0.0.1:8080/'
# The host's lines (host_mdns.hpp's refresh, host_test_services.hpp's listen: change both).
NO_ROUTE = ('mdns: no default route (--interface IF names one): vtr.local waits for an '
            'interface')
NO_INTERFACE = 'mdns: no interface nosuch0: vtr.local waits for it'
REFUSED = re.compile(r'^test services: cannot listen on port 9 \(discard\): Permission denied '
                     r'\(ports below 1024 need CAP_NET_BIND_SERVICE\)$')


def chargen_expected(lines):
    """RFC 864's first `lines` lines as bulk.hpp's chargen_pattern writes them."""
    out = bytearray()
    for line in range(lines):
        out += bytes(32 + (line + column) % 95 for column in range(72)) + b'\r\n'
    return bytes(out)


def start(args):
    """The process once it printed its serving line, or raises."""
    proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    line = proc.stdout.readline().strip()
    if line != SERVING:
        proc.kill()
        proc.wait()
        raise RuntimeError('first stdout line %r, wanted %r; stderr %r' %
                           (line, SERVING, proc.stderr.read()[-1000:]))
    return proc


def stop(proc, notice=None):
    """SIGTERM: raises unless the process exits 0 and its stderr holds `notice` (None: any
    stderr)."""
    proc.send_signal(signal.SIGTERM)
    code = proc.wait(timeout=10)
    err = proc.stderr.read()
    if code != 0:
        raise RuntimeError('exit status %d after SIGTERM, wanted 0; stderr %r' % (code, err))
    if notice is not None:
        if notice not in err.splitlines():
            raise RuntimeError('stderr %r has no line %r' % (err, notice))
        print('services_linux: notice %r, exit 0' % notice)


def check_discard():
    with socket.create_connection(('127.0.0.1', 9), timeout=5) as s:
        s.sendall(b'x' * DISCARDED)
        s.shutdown(socket.SHUT_WR)
        back = s.recv(4096)
    if back:
        raise RuntimeError('discard sent %r, wanted nothing' % back[:40])
    print('services_linux: discard took %d bytes and sent none' % DISCARDED)


def check_chargen():
    want = chargen_expected(CHARGEN_LINES)
    got = bytearray()
    with socket.create_connection(('127.0.0.1', 19), timeout=5) as s:
        while len(got) < len(want):
            data = s.recv(65536)
            if not data:
                break
            got += data
    if bytes(got[:len(want)]) != want:
        raise RuntimeError('chargen sent %r..., wanted %r...' % (bytes(got[:80]), want[:80]))
    print('services_linux: chargen sent RFC 864\'s first %d lines' % CHARGEN_LINES)


def http_get(timeout=5):
    """GET / on port 8080 over a fresh connection: the response's status line."""
    with socket.create_connection(('127.0.0.1', 8080), timeout=timeout) as s:
        s.sendall(b'GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n')
        got = b''
        while b'\r\n' not in got:
            data = s.recv(4096)
            if not data:
                break
            got += data
    return got.split(b'\r\n', 1)[0].decode('latin-1')


def check_limit():
    """Step 4: web::connection_limit{LIMIT}: LIMIT idle connections held, the next is answered
    503; once one of them closes, a request is served again."""
    held = [socket.create_connection(('127.0.0.1', 8080), timeout=5) for _ in range(LIMIT)]
    try:
        status = http_get()
        if status != 'HTTP/1.1 503 Service Unavailable':
            raise RuntimeError('with %d connections held: %r, wanted 503' % (LIMIT, status))
        held.pop().close()
        deadline = time.monotonic() + 5
        while True:
            status = http_get()
            if status == 'HTTP/1.1 200 OK':
                break
            if time.monotonic() > deadline:
                raise RuntimeError('after a held connection closed: %r, wanted 200' % status)
            time.sleep(0.1)
    finally:
        for s in held:
            s.close()
    print('services_linux: %d connections held, the next answered 503, then served once one '
          'closed' % LIMIT)


def check_relink(binary):
    """Step 6: raises unless the name is announced again after eth0 goes down and up."""
    listener = netns.MdnsListener('eth0', 'vtr')
    started_at = time.monotonic()
    proc = start([binary, '--port', '8080', '--interface', 'eth0'])
    try:
        if listener.wait_for(ADDR, started_at, 15) is None:
            raise RuntimeError('vtr.local was not announced with %s' % ADDR)
        r = subprocess.run(['dig', '+short', '+time=2', '+tries=1', '-p', '5353', '@' + ADDR,
                            'vtr.local', 'A'], capture_output=True, text=True, timeout=10)
        if r.stdout.split() != [ADDR]:
            raise RuntimeError('dig by unicast from %s: %r, wanted %s' % (ADDR, r.stdout, ADDR))
        print('services_linux: a unicast query from an on-link source answered')
        # Both announcements first: one that fails while the link is down is sent again
        # when it returns, and would pass for the probe and announcements that the
        # link's return starts.
        if not listener.wait_for_count(ADDR, 2, 5):
            raise RuntimeError('vtr.local was announced once, wanted twice')
        netns.sh('ip', 'link', 'set', 'eth0', 'down')
        time.sleep(DOWN_FOR)
        netns.sh('ip', 'link', 'set', 'eth0', 'up')
        up_at = time.monotonic()
        seen_at = listener.wait_for(ADDR, up_at, ANNOUNCED_WITHIN)
        if seen_at is None:
            raise RuntimeError('no announcement within %.1f s of the link\'s return' %
                               ANNOUNCED_WITHIN)
        print('services_linux: announced again %.2f s after the link came back' %
              (seen_at - up_at))
        stop(proc)
    finally:
        listener.stop()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def check_refused(binary):
    r = subprocess.run(['setpriv', '--bounding-set=-net_bind_service', binary, '--port', '8080'],
                       capture_output=True, text=True, timeout=10)
    if r.returncode != 1 or SERVING in r.stdout:
        raise RuntimeError('without CAP_NET_BIND_SERVICE: exit %d, stdout %r, wanted 1 and no '
                           'serving line' % (r.returncode, r.stdout))
    if not any(REFUSED.match(line) for line in r.stderr.splitlines()):
        raise RuntimeError('without CAP_NET_BIND_SERVICE: stderr %r, wanted a line matching %r'
                           % (r.stderr, REFUSED.pattern))
    print('services_linux: refused without CAP_NET_BIND_SERVICE, exit 1')


def check_descriptors(binary):
    """Step 9: a hard limit of one descriptor less than the connections need."""
    # Each connection, the two listeners, each listener's accept queue (as many connections,
    # and one it closes as overflow) and the reserve of 64 (web/app.hpp's descriptors_needed).
    needed = 3 * LIMIT + 68
    allowed = needed - 1
    r = subprocess.run([binary, '--port', '8080'], capture_output=True, text=True, timeout=10,
                       check=False, preexec_fn=lambda: resource.setrlimit(
                           resource.RLIMIT_NOFILE, (allowed, allowed)))
    wanted = 'web::connection_limit: %d connections need %d descriptors ' % (LIMIT, needed)
    if r.returncode != 2 or not r.stderr.startswith(wanted) or \
            'RLIMIT_NOFILE allows %d\n' % allowed not in r.stderr:
        raise RuntimeError('RLIMIT_NOFILE %d: exit %d, stderr %r; wanted 2 and %r' % (
            allowed, r.returncode, r.stderr[-300:], wanted))
    print('services_linux: refused with a descriptor too few, exit 2')


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns()
    # The multicast route leads to eth1, so what reaches eth0 left by the socket's interface.
    netns.setup_dummy('eth0', ADDR + '/24', multicast=False)
    netns.setup_dummy('eth1', OTHER + '/24')
    problem = None
    proc = None
    try:
        proc = start([binary, '--port', '8080'])
        check_discard()
        check_chargen()
        check_limit()
        stop(proc, NO_ROUTE)
        proc = start([binary, '--port', '8080', '--interface', 'nosuch0'])
        stop(proc, NO_INTERFACE)
        check_relink(binary)
        check_refused(binary)
        check_descriptors(binary)
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as e:
        problem = str(e)
    finally:
        if proc and proc.poll() is None:
            proc.kill()
            proc.wait()
    if problem:
        sys.exit('services_linux FAILED: ' + problem)
    print('services_linux ok')


if __name__ == '__main__':
    main()
