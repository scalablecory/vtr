#!/usr/bin/env python3
"""The Linux host with more than a thousand connections at once (ctest
hello_web_many_linux), on tests/many_app.cpp (web::connection_limit{LIMIT}) over loopback
in an unprivileged network namespace. In order:

1. LIMIT connections are opened and held, each sends a request, and every one is
   answered 200 with the greeting while all of them are still open: the ring's operation
   table, completion queue and provided buffers grow with the connections (decision
   0124), past the 1024 operations the ring used to hold;
2. one connection more, with LIMIT held, is answered 503 (the limit, not memory, bounds
   them);
3. once those close, a request is served again, and SIGTERM ends the process with 0.

usage: many_linux_test.py BINARY
"""
import os
import resource
import selectors
import signal
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'netns'))
import netns  # noqa: E402

LIMIT = 1200  # many_app.cpp's web::connection_limit: change both
PORT = 8080
SERVING = 'serving on http://127.0.0.1:%d/' % PORT
REQUEST = b'GET / HTTP/1.1\r\nHost: vtr\r\n\r\n'
GREETING = b'Hello from vtr!\n'
DEADLINE = 5.0  # seconds for every exchange of one step (each takes milliseconds)


def start(binary):
    """The process once it printed its serving line, or raises."""
    proc = subprocess.Popen([binary, '--port', str(PORT)], stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    line = proc.stdout.readline().strip()
    if line != SERVING:
        proc.kill()
        proc.wait()
        raise RuntimeError('first stdout line %r, wanted %r; stderr %r' %
                           (line, SERVING, proc.stderr.read()[-1000:]))
    return proc


def connect_many(count):
    """`count` connected sockets, non-blocking."""
    held = []
    for _ in range(count):
        s = socket.create_connection(('127.0.0.1', PORT), timeout=DEADLINE)
        s.setblocking(False)
        held.append(s)
    return held


def exchange(held):
    """Sends REQUEST on every socket in `held` and reads until each has a whole response
    (its head and a Content-Length body); the responses, in `held`'s order."""
    got = [b''] * len(held)
    sel = selectors.DefaultSelector()
    for i, s in enumerate(held):
        s.sendall(REQUEST)
        sel.register(s, selectors.EVENT_READ, i)
    pending = len(held)
    end = time.monotonic() + DEADLINE
    while pending and time.monotonic() < end:
        for key, _ in sel.select(timeout=1.0):
            i = key.data
            data = key.fileobj.recv(65536)
            got[i] += data
            if not data or complete(got[i]):
                sel.unregister(key.fileobj)
                pending -= 1
    sel.close()
    return got


def complete(response):
    """Whether `response` holds a head and the body its Content-Length names."""
    head, sep, body = response.partition(b'\r\n\r\n')
    if not sep:
        return False
    for line in head.split(b'\r\n')[1:]:
        name, _, value = line.partition(b':')
        if name.strip().lower() == b'content-length':
            return len(body) >= int(value)
    return True


def status(response):
    """The status code of `response`'s first line, or None."""
    parts = response.split(b' ', 2)
    return int(parts[1]) if len(parts) > 1 and parts[1].isdigit() else None


def check(binary):
    """Steps 1 to 3; the first problem, or None."""
    proc = start(binary)
    held = []
    try:
        held = connect_many(LIMIT)
        answers = exchange(held)
        served = sum(1 for a in answers if status(a) == 200 and a.endswith(GREETING))
        if served != LIMIT:
            bad = [a[:60] for a in answers if status(a) != 200][:3]
            return '%d of %d held connections served; first others: %r' % (served, LIMIT, bad)
        print('many_linux: %d connections served at once' % LIMIT)
        extra = connect_many(1)
        answer = exchange(extra)[0]
        extra[0].close()
        if status(answer) != 503:
            return 'connection %d with %d held: %r, wanted 503' % (LIMIT + 1, LIMIT,
                                                                   answer[:60])
        print('many_linux: connection %d answered 503' % (LIMIT + 1))
        for s in held:
            s.close()
        held = []
        again = None
        end = time.monotonic() + DEADLINE
        while time.monotonic() < end:  # the server sees the closes as their reads end
            one = connect_many(1)
            again = exchange(one)[0]
            one[0].close()
            if status(again) == 200:
                break
            time.sleep(0.05)
        if status(again) != 200:
            return 'after the closes: %r, wanted 200' % (again or b'')[:60]
        proc.send_signal(signal.SIGTERM)
        code = proc.wait(timeout=10)
        if code != 0:
            return 'SIGTERM: exit %d, stderr %r' % (code, proc.stderr.read()[-500:])
        print('many_linux: served again after the closes; SIGTERM exits 0')
        return None
    finally:
        for s in held:
            s.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    want = LIMIT + 64
    if hard != resource.RLIM_INFINITY and hard < want:
        print('SKIP: the hard RLIMIT_NOFILE %d is under the %d this test holds' % (hard, want))
        sys.exit(77)
    if soft != resource.RLIM_INFINITY and soft < want:
        resource.setrlimit(resource.RLIMIT_NOFILE, (want, hard))
    problem = check(binary)
    if problem:
        print('FAIL: ' + problem)
        sys.exit(1)
    print('many_linux: ok')


if __name__ == '__main__':
    main()
