"""What memory a test took, and whether the kernel killed a process for want of it, as the
lines `check.py` adds to the end of a test's log.

The peak is Linux's `ru_maxrss` of the test's processes (tools/mutate/contain.py reads it):
the resident size of the one process that had the most, not their sum. A process starts with
its parent's, so a small test shows ctest's own (about 16 MB).

That the kernel killed for memory is read from the count `oom_kill` in /proc/vmstat, which
needs no privilege and also counts kills in a cgroup that reached its own limit. It is the
whole machine's: a rise during the test does not prove that the test was the victim, but a
test that SIGKILL ended while it rose very likely was."""
import re

VMSTAT = '/proc/vmstat'
PREFIX = 'check.py: '  # never a test's own line: ctest -V puts the test's number before it
PEAK = re.compile(r'^check\.py: peak resident size .*$', re.M)
OOM = re.compile(r'^check\.py: the kernel killed \d+ process.*$', re.M)


def oom_kills(path=VMSTAT):
    """How many processes the kernel has killed for memory since it started; None where it
    does not say."""
    try:
        with open(path, encoding='ascii') as f:
            m = re.search(r'^oom_kill (\d+)$', f.read(), re.M)
    except OSError:
        return None
    return int(m.group(1)) if m else None


def lines(peak, before, after):
    """The lines for a run whose largest process had `peak` bytes (None: not known), with
    oom_kills `before` and `after` it."""
    out = []
    if peak:
        out.append(PREFIX + 'peak resident size %.0f MB (its largest process)' % (peak / 1e6))
    if before is not None and after is not None and after > before:
        out.append(PREFIX + 'the kernel killed %d process%s for memory during the run (this '
                   "machine's count, /proc/vmstat)" % (
                       after - before, '' if after - before == 1 else 'es'))
    return out


def notes(out, killed):
    """What of `lines` a failed test's summary repeats: a kill for memory always, the peak
    when a signal ended the test (`killed`) or memory ran out."""
    oom = OOM.findall(out)[-1:]
    return oom + (PEAK.findall(out)[-1:] if oom or killed else [])
