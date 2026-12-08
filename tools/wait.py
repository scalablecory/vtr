#!/usr/bin/env python3
"""Block until a log shows a line, a process exits or a file appears; print one result.

  wait.py --file LOG --until REGEX [--fail REGEX] [--timeout 540] [--tail N]
  wait.py --pid PID [--file LOG] [--timeout 540]
  wait.py --exists PATH [--timeout 540]

For work the harness does not report on by itself: a lab or QEMU target started earlier
(wait for its `ready` line), a CI or soak run started from another shell, a file a job
writes when it finishes. It replaces `sleep N; cat log` and `tail -f | grep`: one call,
one status line, and at most `--tail` lines of the log (default 5, only on failure or
timeout). A job you start yourself with run_in_background needs none of this: its
completion is reported to you.

--until and --fail are searched in the lines added since the call began unless
--from-start is given. The exit status is 0 when the condition was met, 1 when --fail
matched or the process ended without --until, 124 on timeout. The default timeout stays
under the 10-minute limit of a foreground command; for longer waits call it again.
"""
import argparse
import os
import re
import sys
import time


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    try:  # a zombie has exited
        return open('/proc/%d/stat' % pid).read().rsplit(')', 1)[1].split()[0] != 'Z'
    except OSError:
        return False


def tail(path, n):
    if not path or n <= 0 or not os.path.exists(path):
        return
    lines = [l for l in open(path, errors='replace').read().splitlines() if l.strip()]
    for l in lines[-n:]:
        print('    ' + l[:300])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('--file')
    ap.add_argument('--until')
    ap.add_argument('--fail')
    ap.add_argument('--pid', type=int)
    ap.add_argument('--exists')
    ap.add_argument('--timeout', type=float, default=540)
    ap.add_argument('--tail', type=int, default=5)
    ap.add_argument('--from-start', action='store_true')
    a = ap.parse_args()
    if not (a.until and a.file) and a.pid is None and not a.exists:
        ap.error('give --file with --until, or --pid, or --exists')
    until = re.compile(a.until) if a.until else None
    fail = re.compile(a.fail) if a.fail else None
    start = time.monotonic()
    pos = 0
    if a.file and not a.from_start and os.path.exists(a.file):
        pos = os.path.getsize(a.file)
    pending = ''

    def done(ok, what, status, show_tail):
        print('[%s] %s (%.0f s)' % ('ok' if ok else 'FAIL', what, time.monotonic() - start))
        if show_tail:
            tail(a.file, a.tail)
        return status

    while True:
        if a.file and (until or fail) and os.path.exists(a.file):
            if os.path.getsize(a.file) < pos:
                pos = 0  # truncated or replaced
            with open(a.file, errors='replace') as f:
                f.seek(pos)
                chunk = f.read()
                pos = f.tell()
            lines = (pending + chunk).split('\n')
            pending = lines.pop()
            for line in lines:
                if fail and fail.search(line):
                    return done(False, 'failure line: ' + line.strip()[:200], 1, True)
                if until and until.search(line):
                    return done(True, line.strip()[:200], 0, False)
        if a.exists and os.path.exists(a.exists):
            return done(True, a.exists + ' exists', 0, False)
        if a.pid is not None and not alive(a.pid):
            if until:
                return done(False, 'process %d ended without the awaited line' % a.pid, 1, True)
            return done(True, 'process %d ended' % a.pid, 0, bool(a.file))
        if time.monotonic() - start >= a.timeout:
            return done(False, 'timed out after %.0f s' % a.timeout, 124, True)
        time.sleep(0.2)


if __name__ == '__main__':
    sys.exit(main())
