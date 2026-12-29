#!/usr/bin/env python3
"""Keep a server on the processors that it was given.

    processors.py PID

`taskset` binds what a program starts with, but a thread may choose again: MsQuic makes a worker
for each processor of the machine and binds it there, whatever its process was given. So whoever
starts a server calls keep() once it listens, and strays() after its first requests: a run in
which a thread is outside does not count. The program does both for a server that runs already,
on the processors of its caller, and exits with 1 when a thread leaves again within a second.
"""
import contextlib
import os
import sys
import time


def strays(pid, given):
    """The threads of a program that may run on another processor than the given ones."""
    found = []
    for thread in map(int, os.listdir('/proc/%d/task' % pid)):
        with contextlib.suppress(ProcessLookupError):  # it has ended meanwhile
            if not os.sched_getaffinity(thread) <= given:
                found.append(thread)
    return found


def keep(pid, given):
    """Binds each such thread to the given processors, those too that start meanwhile."""
    for _ in range(100):
        outside = strays(pid, given)
        if not outside:
            return
        for thread in outside:
            with contextlib.suppress(ProcessLookupError):
                os.sched_setaffinity(thread, given)
    raise RuntimeError('the threads of program %d do not stay on processors %s'
                       % (pid, sorted(given)))


def main():
    if len(sys.argv) != 2 or not sys.argv[1].isdigit():
        sys.exit(__doc__)
    pid, given = int(sys.argv[1]), os.sched_getaffinity(0)
    try:
        moved = len(strays(pid, given))
        keep(pid, given)
        time.sleep(1)
        outside = strays(pid, given)
    except FileNotFoundError:
        sys.exit('no program %d runs' % pid)
    if outside:
        sys.exit('%d threads left processors %s again' % (len(outside), sorted(given)))
    print('program %d is on processors %s; %d threads were not' % (pid, sorted(given), moved))


if __name__ == '__main__':
    main()
