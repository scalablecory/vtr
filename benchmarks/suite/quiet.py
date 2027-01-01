"""Whether other programs compute on this computer, for who measures here."""
import contextlib
import os
import time

QUIET = 0.25  # processors' worth of other programs that may compute
PATIENCE = 120  # seconds to wait for that


def ticks():
    """What all processors computed so far, in ticks: all but idle and waiting for a disk."""
    with open('/proc/stat', encoding='ascii') as f:
        words = f.readline().split()
    return sum(map(int, words[1:4])) + sum(map(int, words[6:9]))


def of_programs():
    """Of each program its name and what it computed so far."""
    out = {}
    for pid in filter(str.isdigit, os.listdir('/proc')):
        with contextlib.suppress(OSError, ValueError, IndexError):
            with open('/proc/%s/stat' % pid, encoding='utf-8', errors='replace') as f:
                name, _, rest = f.read().partition('(')[2].rpartition(')')
            words = rest.split()
            out[int(pid)] = name, int(words[11]) + int(words[12])
    return out


def others(seconds=1.0):
    """How many processors' worth other programs compute now, and the names of the busiest."""
    before, theirs = ticks(), of_programs()
    time.sleep(seconds)
    after, now = ticks(), of_programs()
    whole = os.sysconf('SC_CLK_TCK') * seconds
    used = sorted(((ran - theirs[pid][1], name) for pid, (name, ran) in now.items()
                   if pid in theirs and pid != os.getpid()), reverse=True)
    return (after - before) / whole, list(dict.fromkeys(
        name for ran, name in used[:3] if ran > 0.05 * whole))


def wait_for_quiet(patience=PATIENCE, look=others):
    """What other programs still compute after that time; empty: hardly anything."""
    end = time.monotonic() + patience
    while True:
        busy, names = look()
        if busy <= QUIET:
            return ''
        told = '%.1f processors of other programs (%s)' % (
            busy, ', '.join(names) or 'not seen which')
        if time.monotonic() >= end:
            return told
        print('waiting for a quiet computer:', told, flush=True)
        time.sleep(5)
