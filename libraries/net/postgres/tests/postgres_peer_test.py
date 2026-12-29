#!/usr/bin/env python3
"""The library against a real PostgreSQL 16: postgres_peer_test.py PROGRAM peer|outage

PROGRAM is postgres_peer (postgres_peer.cpp). `peer`: every type and the errors by name, then a
request to give a statement up that the server hears seconds too late. `outage`: many callers,
while this script ends single connections, kills one of the server's processes (upon which the
server ends all others and recovers), stops the server and starts it again. What each caller was
told is compared with what is in the table.

After each of these the program is asked whether every caller has been served again, and it answers
when that is so. So no time of this script is compared with one of the program, and a busy machine
makes the test slower, not wrong.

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

LONGEST = 60  # seconds, of what takes milliseconds


def pids(both):
    return [int(pid) for pid in both.sql(
        "select pid from pg_stat_activity where usename = 'shop' and state <> 'idle';").split()]


def late(both, program, address):
    """The first process alone takes connections, so without it no request to cancel is heard."""
    child = subprocess.Popen([program, address, 'shop', 'late'], stdin=subprocess.PIPE,
                             stderr=subprocess.PIPE, text=True)
    first = both.running['postgres'].pid
    try:
        assert child.stderr.readline() == 'started\n'
        os.kill(first, signal.SIGSTOP)
        child.stdin.write('stopped\n')
        child.stdin.flush()
        told = child.stderr.readline()
        assert told == 'going on\n', told + child.stderr.read()
        os.kill(first, signal.SIGCONT)
        told = child.stderr.read()
        child.wait(LONGEST)
    finally:
        os.kill(first, signal.SIGCONT)
        child.kill()
    print(told, end='')
    assert child.returncode == 0, 'late: the program ended with %d' % child.returncode


def wait_for(what, found):
    """What `found` returns, as soon as that is something."""
    end = time.monotonic() + LONGEST
    while not (it := found()):
        assert time.monotonic() < end, '%s: not in %d s' % (what, LONGEST)
        time.sleep(0.01)
    return it


def gone(processes):
    def left():
        for pid in processes:
            try:
                os.kill(pid, 0)
                return True
            except ProcessLookupError:
                pass
        return False
    wait_for('the end of the processes %s' % processes, lambda: not left())


def ask(child, question, event):
    """The program's answer to "served" or "away", once `event` has happened; the number of things
    that it knows nothing of by then."""
    child.stdin.write(question + '\n')
    child.stdin.flush()
    told = child.stderr.readline()
    print('%s: %s' % (event, told), end='', flush=True)
    assert told.startswith(question + ' after '), '%s: %s' % (event, told or 'the program ended')
    return int(told.split()[-1])


def end_some(both, child):
    """Ends single connections in the middle of their work, until a caller cannot know what became
    of that; three times at least."""
    for turn in range(1, 101):
        ended = wait_for('sessions with work', lambda: pids(both))[:3]
        for pid in ended:
            both.sql('select pg_terminate_backend(%d);' % pid)
        gone(ended)
        if ask(child, 'served', '%d connections ended' % len(ended)) > 0 and turn >= 3:
            return
    raise AssertionError('300 connections ended, and none in the middle of a commit')


def crash(both, child):
    """Kills a process that works, upon which the server ends all others."""
    def killed():
        sessions = [int(pid) for pid in both.sql(
            "select pid from pg_stat_activity where usename = 'shop';").split()]
        for pid in pids(both)[:1]:
            try:
                os.kill(pid, signal.SIGKILL)
                return sessions
            except ProcessLookupError:  # it has ended meanwhile
                pass
        return None
    gone(wait_for('a session with work', killed))
    ask(child, 'served', 'the server crashed')


def load(both, program, address):
    # A file, since a pipe that nobody reads would stop the program in the middle.
    saying = tempfile.TemporaryFile('w+')
    child = subprocess.Popen([program, address, 'shop', 'load'], stdin=subprocess.PIPE,
                             stdout=saying, stderr=subprocess.PIPE, text=True)
    try:
        ask(child, 'served', 'started')
        end_some(both, child)
        crash(both, child)
        both.stop_postgres()
        ask(child, 'away', 'the server stopped')
        both.start_postgres()
        ask(child, 'served', 'the server started again')
        child.stdin.write('done\n')
        child.stdin.flush()
        print(child.stderr.read(), end='')
        child.wait(LONGEST)
    finally:
        child.kill()
    saying.seek(0)
    out = saying.read()
    assert child.returncode == 0, 'the program ended with %d' % child.returncode
    wait_for('the end of what was given up', lambda: not pids(both))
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
    assert all(words[word] for word in ('kept', 'not_kept', 'unknown')), 'nothing was cut'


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
        done = subprocess.run([program, address, 'shop', 'values'], timeout=2 * LONGEST,
                              check=False)
        assert done.returncode == 0, 'values: the program ended with %d' % done.returncode
        late(server, program, address)
    return 0


if __name__ == '__main__':
    sys.exit(main())
