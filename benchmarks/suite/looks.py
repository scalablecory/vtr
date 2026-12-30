#!/usr/bin/env python3
"""Tells the load tool on Windows how much the databases in WSL compute, whom Windows cannot see.

    looks.py PORT...

It says "ready" once it knows which programs listen at these ports of 127.0.0.1. Then it answers
each line of its input with what they and their children had computed until then, all in numbers:

    at NS                               on the clock that never goes back
    process PID COMPUTED CHILDREN MEMORY SHARED FILES
    thread TID PID COMPUTED WAITED 0,2  the last: the processors on which it may run
    end                                 or "gone": one of the programs has ended

COMPUTED and WAITED are in nanoseconds, CHILDREN what its ended ones had computed. It ends with its
input. It runs on the processors of the databases, so that it takes none from the others.

Where the databases have a machine of their own (machine/there.py), a file beside their ports has
the command that starts this script there, and that one answers.
"""
import contextlib
import json
import os
import re
import sys
import time

import database

TICK = 1_000_000_000 // os.sysconf('SC_CLK_TCK')
GONE = (FileNotFoundError, ProcessLookupError)


def read(name):
    with open(name, encoding='utf-8', errors='replace') as f:
        return f.read()


def all_processes():
    """By number: its parent, what its ended children had computed, and whether it has ended."""
    out = {}
    for each in filter(str.isdecimal, os.listdir('/proc')):
        with contextlib.suppress(*GONE):
            # The name before the last bracket may have anything in it.
            words = read('/proc/%s/stat' % each).rpartition(')')[2].split()
            out[int(each)] = (int(words[1]), (int(words[13]) + int(words[14])) * TICK,
                              words[0] in 'ZX')
    return out


def who_listens(ports):
    """The programs of this user. One port without one: nobody."""
    sockets = {}
    for line in read('/proc/net/tcp').splitlines()[1:]:
        words = line.split()
        port = int(words[1].partition(':')[2], 16)
        if words[3] == '0A' and port in ports:
            sockets['socket:[%s]' % words[9]] = port
    found, seen = [], set()
    for each in filter(str.isdecimal, os.listdir('/proc')):
        with contextlib.suppress(PermissionError, *GONE):
            for file in os.listdir('/proc/%s/fd' % each):
                with contextlib.suppress(*GONE):
                    port = sockets.get(os.readlink('/proc/%s/fd/%s' % (each, file)))
                    if port:
                        seen.add(port)
                        found.append(int(each))
    if seen != set(ports):
        return []
    # A child has the socket of its parent.
    parents = all_processes()
    return sorted({one for one in found if parents.get(one, (0,))[0] not in found})


def family(programs, processes):
    """These and their children, and those of the children."""
    out, left = [], list(programs)
    while left:
        one = left.pop()
        if one in processes and one not in out:
            out.append(one)
            left += [each for each, (parent, _, _) in processes.items() if parent == one]
    return out


def clock_of(process):
    """What it computes, as clock_getcpuclockid(3) numbers that clock. Python has no such call."""
    return ~process << 3 | 2


def held(process):
    """Bytes of its own, those that it shares, and its files."""
    size = {name: int(kilobytes) * 1024 for name, kilobytes in re.findall(
        r'^(\w+):\s+(\d+) kB$', read('/proc/%d/status' % process), re.MULTILINE)}
    try:
        files = len(os.listdir('/proc/%d/fd' % process))
    except PermissionError:  # it is ending: it has none any more, and only root may ask
        files = 0
    return size.get('RssAnon', 0) + size.get('VmSwap', 0), size.get('RssShmem', 0), files


def look(programs):
    """The lines of one answer."""
    processes = all_processes()
    if any(processes.get(each, (0, 0, True))[2] for each in programs):
        return ['gone']
    all_of_them = family(programs, processes)
    out = ['at %d' % time.monotonic_ns()]
    # What each had computed comes first, and close to the time above.
    computed = {}
    for each in all_of_them:
        with contextlib.suppress(OSError):
            computed[each] = time.clock_gettime_ns(clock_of(each))
    for each, its in computed.items():
        with contextlib.suppress(*GONE):
            out.append('process %d %d %d %d %d %d' % (each, its, processes[each][1], *held(each)))
            for thread in sorted(map(int, os.listdir('/proc/%d/task' % each))):
                with contextlib.suppress(*GONE):
                    folder = '/proc/%d/task/%d/' % (each, thread)
                    if not read(folder + 'comm').startswith('iou-'):  # the system's own, for it
                        ran, waited = read(folder + 'schedstat').split()[:2]
                        out.append('thread %d %d %s %s %s' % (thread, each, ran, waited, ','.join(
                            map(str, sorted(os.sched_getaffinity(thread))))))
    return [*out, 'end']


def main():
    if len(sys.argv) < 2 or not all(map(str.isdecimal, sys.argv[1:])):
        sys.exit(__doc__)
    with contextlib.suppress(FileNotFoundError):
        command = json.loads(read(os.path.join(database.folder(), 'run', 'looks')))
        os.execvp(command[0], [*command, *sys.argv[1:]])
    programs = who_listens(list(map(int, sys.argv[1:])))
    if not programs:
        sys.exit('looks.py: no program of this user listens at each of these ports')
    os.sched_setaffinity(0, os.sched_getaffinity(programs[0]))
    print('ready', flush=True)
    for _ in sys.stdin:
        print('\n'.join(look(programs)), flush=True)


if __name__ == '__main__':
    main()
