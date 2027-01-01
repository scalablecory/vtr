#!/usr/bin/env python3
"""The Linux host without a connection limit (ctest hello_web_many_linux), on
tests/many_app.cpp over loopback in an unprivileged network namespace. In order:

1. HELD connections are opened and held, and each sends a request while the process is
   stopped, so that all of them wait for it at once, more than its completion queue has
   entries; every one is answered 200 with the greeting while all of them are still open:
   the ring's operation table and provided buffers grow with the connections, and a full
   completion queue loses nothing (decision 0124);
2. once those close, a request is served, and SIGTERM ends the process with 0;
3. with no descriptor for so many (a hard RLIMIT_NOFILE of DESCRIPTORS), the process holds
   DESCRIPTORS - KEPT connections, and a burst of BURST more, which is more than it has
   descriptors left for, is told 503 at once, each of them, with every held one still open;
4. once those close, a request is served again;
5. with a limit that leaves room for no connection, the process ends with 2 and says so;
6. a client that sends requests and reads no answer holds the end after SIGTERM for
   LAST_ANSWERS, and not for the server's write_timeout.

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

HELD = 3000  # over the 2048 entries of the ring's completion queue (uring::ring::init)
# What the host keeps for itself: web/app.hpp's descriptor_reserve and refusal_descriptors,
# and its two listeners (main.cpp's connections_by_descriptors).
KEPT = 64 + 64 + 2
DESCRIPTORS = 300
BURST = 400
LAST_ANSWERS = 5.0  # seconds; web/app.hpp's, at the end of its run
PORT = 8080
SERVING = 'serving on http://127.0.0.1:%d/' % PORT
REQUEST = b'GET / HTTP/1.1\r\nHost: vtr\r\n\r\n'
GREETING = b'Hello from vtr!\n'
DEADLINE = 5.0  # seconds for every exchange of one step (each takes milliseconds)


def limited(descriptors):
    """What a child does before its program: a hard RLIMIT_NOFILE of `descriptors`."""
    return lambda: resource.setrlimit(resource.RLIMIT_NOFILE, (descriptors, descriptors))


def start(binary, before=None):
    """The process once it printed its serving line, or raises."""
    proc = subprocess.Popen([binary, '--port', str(PORT)], stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, preexec_fn=before)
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


def answers_to(held, request=REQUEST):
    """Sends `request` on every socket in `held` and reads until each has a whole response
    (its head and a Content-Length body) or its end; what came, in `held`'s order."""
    got = [b''] * len(held)
    sel = selectors.DefaultSelector()
    for i, s in enumerate(held):
        if request:
            s.sendall(request)
        sel.register(s, selectors.EVENT_READ, i)
    pending = len(held)
    end = time.monotonic() + DEADLINE
    while pending and time.monotonic() < end:
        for key, _ in sel.select(timeout=1.0):
            i = key.data
            try:
                data = key.fileobj.recv(65536)
            except ConnectionResetError:
                data = b''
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


def others(answers, wanted):
    """How many of `answers` have the status `wanted`, and the first three that don't."""
    bad = [a[:60] for a in answers if status(a) != wanted]
    return len(answers) - len(bad), bad[:3]


def at_once(proc, step):
    """What `step` returns, a function that runs while the process is stopped."""
    proc.send_signal(signal.SIGSTOP)
    try:
        return step()
    finally:
        proc.send_signal(signal.SIGCONT)


def send_all(held):
    """Sends REQUEST on each of `held`."""
    for s in held:
        s.sendall(REQUEST)


def served_again():
    """Whether a new connection is served within DEADLINE of now."""
    end = time.monotonic() + DEADLINE
    while time.monotonic() < end:  # the server sees the closes as their reads end
        one = connect_many(1)
        answer = answers_to(one)[0]
        one[0].close()
        if status(answer) == 200:
            return True
        time.sleep(0.05)
    return False


def ended(proc):
    """SIGTERM ends the process with 0: why not, or None."""
    proc.send_signal(signal.SIGTERM)
    code = proc.wait(timeout=10)
    if code != 0:
        return 'SIGTERM: exit %d, stderr %r' % (code, proc.stderr.read()[-500:])
    return None


def check_unlimited(proc, held):
    """Steps 1 and 2, `held` being the list that the caller closes."""
    held += connect_many(HELD)
    at_once(proc, lambda: send_all(held))
    answers = answers_to(held, b'')
    served, bad = others(answers, 200)
    if served != HELD or any(not a.endswith(GREETING) for a in answers):
        return '%d of %d held connections served; first others: %r' % (served, HELD, bad)
    print('many_linux: %d connections served at once' % HELD)
    for s in held:
        s.close()
    if not served_again():
        return 'nothing is served after the closes'
    return ended(proc)


def check_out_of_descriptors(proc, held):
    """Steps 3 and 4, `held` being the list that the caller closes."""
    room = DESCRIPTORS - KEPT
    held += connect_many(room)
    served, bad = others(answers_to(held), 200)
    if served != room:
        return '%d of %d connections served with %d descriptors; first others: %r' % (
            served, room, DESCRIPTORS, bad)
    burst = at_once(proc, lambda: connect_many(BURST))
    began = time.monotonic()
    refused, bad = others(answers_to(burst, b''), 503)
    took = time.monotonic() - began
    for s in burst:
        s.close()
    if refused != BURST:
        return '%d of a burst of %d told 503 in %.1f s; first others: %r' % (
            refused, BURST, took, bad)
    print('many_linux: %d served with %d descriptors, and a burst of %d told 503' % (
        room, DESCRIPTORS, BURST))
    for s in held:
        s.close()
    if not served_again():
        return 'nothing is served after the closes'
    return ended(proc)


def check_no_room(binary):
    """Step 5."""
    run = subprocess.run([binary, '--port', str(PORT)], capture_output=True, text=True,
                         timeout=10, check=False, preexec_fn=limited(KEPT))
    wanted = 'RLIMIT_NOFILE allows %d descriptors, and the host needs %d for itself ' \
             'and one for each connection\n' % (KEPT, KEPT)
    if run.returncode != 2 or run.stderr != wanted:
        return '%d descriptors: exit %d, stderr %r; wanted 2 and %r' % (
            KEPT, run.returncode, run.stderr[-300:], wanted)
    print('many_linux: no room for a connection is refused at the start')
    return None


def check_nobody_reads(proc, held):
    """Step 6, `held` being the list that the caller closes."""
    deaf = socket.create_connection(('127.0.0.1', PORT), timeout=1.0)
    held.append(deaf)
    try:
        while True:  # until the answers fill both ends, and the server reads no more
            deaf.sendall(REQUEST * 100)
    except TimeoutError:
        pass
    began = time.monotonic()
    problem = ended(proc)
    took = time.monotonic() - began
    if problem is None and not LAST_ANSWERS - 1 < took < LAST_ANSWERS + 2:
        problem = 'the end took %.1f s with a client that reads nothing' % took
    if problem is None:
        print('many_linux: a client that reads nothing holds the end for %.1f s' % took)
    return problem


def check(binary):
    """Steps 1 to 6; the first problem, or None."""
    for before, steps in ((None, check_unlimited),
                          (limited(DESCRIPTORS), check_out_of_descriptors),
                          (None, check_nobody_reads)):
        held = []
        proc = start(binary, before)
        try:
            problem = steps(proc, held)
        finally:
            for s in held:
                s.close()
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        if problem:
            return problem
    return check_no_room(binary)


def main():
    binary = sys.argv[1]
    netns.reexec_in_netns()
    netns.sh('ip', 'link', 'set', 'lo', 'up')
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    want = HELD + KEPT + 1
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
