#!/usr/bin/env python3
"""The Linux host's parts for web::test_services and web::mdns (ctest
hello_web_services_linux), on tests/services_app.cpp in an unprivileged network namespace
with loopback alone (no default route). In order:

1. the process serves: its serving line, and on stderr the mDNS part's notice that there is
   no default route, so vtr.local waits for an interface (a notice, not a refusal);
2. discard (port 9) takes DISCARDED bytes and sends none back, closing at the client's end;
3. chargen (port 19) sends RFC 864's lines (72 printable characters each, every line one
   character on from the one before, CRLF), CHARGEN_LINES of them checked;
4. SIGTERM: the process exits 0;
5. with --interface nosuch0, the notice names that interface instead, and it serves;
6. without CAP_NET_BIND_SERVICE (setpriv drops it from the bounding set), the process
   refuses to start: exit status 1, the refusal line for port 9 on stderr, no serving line.

usage: services_linux_test.py BINARY
"""
import os
import re
import signal
import socket
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

DISCARDED = 1 << 20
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


def stop(proc, notice):
    """SIGTERM: raises unless the process exits 0 and its stderr holds `notice`."""
    proc.send_signal(signal.SIGTERM)
    code = proc.wait(timeout=10)
    err = proc.stderr.read()
    if code != 0:
        raise RuntimeError('exit status %d after SIGTERM, wanted 0; stderr %r' % (code, err))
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


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    problem = None
    proc = None
    try:
        proc = start([binary, '--port', '8080'])
        check_discard()
        check_chargen()
        stop(proc, NO_ROUTE)
        proc = start([binary, '--port', '8080', '--interface', 'nosuch0'])
        stop(proc, NO_INTERFACE)
        check_refused(binary)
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
