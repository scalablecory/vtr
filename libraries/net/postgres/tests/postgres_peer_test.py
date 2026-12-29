#!/usr/bin/env python3
"""The library against a real PostgreSQL 16: postgres_peer_test.py PROGRAM peer|outage

PROGRAM is postgres_peer (postgres_peer.cpp). `peer`: every type and the errors by name, then a
request to give a statement up that the server hears seconds too late. `outage`: many callers
for some seconds, while this script ends single connections, kills one of the server's processes
(upon which the server ends all others and recovers), stops the server and starts it again. What
each caller was told is compared with what is in the table.

The server is this test's own (own_server.py). Where PostgreSQL is not there, this is skipped (77).
"""
import collections
import os
import signal
import subprocess
import sys
import tempfile
import time

from own_server import own_server

SECONDS = 9


def pids(both):
    return [int(pid) for pid in both.sql(
        "select pid from pg_stat_activity where usename = 'shop' and state <> 'idle';").split()]


def late(both, program, address):
    """The first process alone takes connections, so without it no request to cancel is heard."""
    child = subprocess.Popen([program, address, 'shop', 'late'], stderr=subprocess.PIPE, text=True)
    first = both.running['postgres'].pid
    try:
        assert child.stderr.readline() == 'started\n'
        os.kill(first, signal.SIGSTOP)
        time.sleep(7)
        os.kill(first, signal.SIGCONT)
        _, told = child.communicate(timeout=30)
    finally:
        os.kill(first, signal.SIGCONT)
        child.kill()
    print(told, end='')
    assert child.returncode == 0, 'late: the program ended with %d' % child.returncode


def a_busy_one(both, child, begin):
    """A process with a statement or an open transaction. None may have one at some moment; not for
    a quarter of a second, with 60 callers."""
    asked = time.monotonic()
    while not (found := pids(both)):
        if time.monotonic() > asked + 0.25:
            sessions = both.sql("select pid, state, wait_event, clock_timestamp() - state_change "
                                "from pg_stat_activity where usename = 'shop';")
            raise AssertionError(
                'no session had work from %.2f to %.2f s; the program %s; sessions:\n%s' % (
                    asked - begin, time.monotonic() - begin,
                    'runs' if child.poll() is None else 'ended with %d' % child.returncode,
                    sessions or 'none'))
    return found[0]


def load(both, program, address):
    # A file, since a pipe that nobody reads would stop the program in the middle.
    saying = tempfile.TemporaryFile('w+')
    child = subprocess.Popen([program, address, 'shop', 'load', str(SECONDS)],
                             stdout=saying, stderr=subprocess.PIPE, text=True)
    try:
        assert child.stderr.readline() == 'started\n'
        begin = time.monotonic()

        def until(second):
            time.sleep(max(0.0, begin + second - time.monotonic()))
        for second in (1.0, 1.3, 1.6):
            until(second)
            for pid in pids(both)[:3]:
                both.sql('select pg_terminate_backend(%d);' % pid)
        until(2.5)
        os.kill(a_busy_one(both, child, begin), signal.SIGKILL)
        until(5.0)
        both.stop_postgres()
        until(6.0)
        both.start_postgres()
        _, told = child.communicate(timeout=60)
    finally:
        child.kill()
    saying.seek(0)
    out = saying.read()
    print(told, end='')
    assert child.returncode == 0, 'the program ended with %d' % child.returncode
    quarters = [int(n) for n in told.split('second: ')[-1].split()]
    # While single connections end; behind the crash at 2.5 s and before the stop at 5; while it is
    # stopped; and behind that.
    assert min(quarters[4:10]) > 20, 'three connections ended, and nobody was served for a while'
    assert min(quarters[14:19]) > 20, 'the pool did not come back after the crash'
    assert min(quarters[21:24]) == 0, 'the server was never away'
    assert min(quarters[30:35]) > 20, 'the pool did not come back after the stop'
    # Of what was given up nothing may still be on its way.
    for _ in range(100):
        if not pids(both):
            break
        time.sleep(0.05)
    there = collections.Counter(both.sql('select id from things where id < 1000000000;').split())
    wrong = []
    words = collections.Counter()
    for line in out.splitlines():
        word, number = line.split()
        words[word] += 1
        times = there[number]
        if times > 1 or (word == 'kept' and times != 1) or (word == 'not_kept' and times != 0):
            wrong.append('%s is there %d times' % (line, times))
    print('told:', dict(words))
    assert not wrong, '%d wrong: %s' % (len(wrong), wrong[:10])
    assert words['kept'] > 1000 and words['unknown'] > 0, 'nothing was cut'


def main():
    program, part = sys.argv[1:]
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    with own_server() as server:
        address = 'shop@127.0.0.1:%d/shop' % server.postgres
        server.sql('set role shop;'
                   'create table things (id bigint not null, one int unique);'
                   'create table changing (id bigint); insert into changing values (1);')
        if part == 'outage':
            load(server, program, address)
            return 0
        done = subprocess.run([program, address, 'shop', 'values'], timeout=30, check=False)
        assert done.returncode == 0, 'values: the program ended with %d' % done.returncode
        late(server, program, address)
    return 0


if __name__ == '__main__':
    sys.exit(main())
