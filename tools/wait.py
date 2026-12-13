#!/usr/bin/env python3
"""Block until a log shows a line, a process exits or a file appears; print one result.

  wait.py --file LOG --until REGEX [--fail REGEX] [--timeout 540] [--tail N]
  wait.py --pid PID [--file LOG] [--timeout 540]
  wait.py --match REGEX [--file LOG] [--timeout 540]
  wait.py --exists PATH [--timeout 540]

For work the harness does not report on by itself: a lab or QEMU target started earlier
(wait for its `ready` line), a CI or soak run started from another shell, a file a job
writes when it finishes. It replaces `sleep N; cat log` and `tail -f | grep`: one call,
one status line, and at most `--tail` lines of the log (default 5, only on failure or
timeout). A job you start yourself with run_in_background needs none of this: its
completion is reported to you.

--match waits for every process whose command line (arguments joined by spaces) the
regex finds at the start of the call, other than this script and the shells that ran
it; none found is a failure, so a wrong pattern does not pass.

--until and --fail are searched in the lines added since the call began unless
--from-start or --offset is given.

One call waits at most --cap seconds (default 100): the Bash tool kills a foreground
command after 120 s unless it was given a longer timeout. When the cap ends the call
before --timeout does, it prints a `[waiting]` line with the command that resumes the
wait where it stopped (the log offset reached and the --timeout left) and exits 3, so a
chained `wait.py ... && next` does not run `next`. Run that command to wait again. In a
call given a longer Bash timeout, or with run_in_background, pass --cap 0 to wait the
whole --timeout at once.

Exit status: 0 when the condition was met, 1 when --fail matched, the process ended
without --until, or --match found no process; 3 when the cap ended the call (still
waiting); 124 when --timeout expired.
"""
import argparse
import os
import re
import shlex
import sys
import time

DEFAULT_CAP_SECONDS = 100  # under the Bash tool's 120 s default foreground limit
STILL_WAITING = 3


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


def parent_of(pid):
    try:
        return int(open('/proc/%d/stat' % pid).read().rsplit(')', 1)[1].split()[1])
    except (OSError, ValueError, IndexError):
        return 0


def ancestors():
    """This process and its parents: their command lines contain the pattern too."""
    pids = set()
    pid = os.getpid()
    while pid > 1 and pid not in pids:
        pids.add(pid)
        pid = parent_of(pid)
    return pids


def matching(pattern):
    """The pids whose command line the pattern finds, sorted, ancestors excluded."""
    skip = ancestors()
    found = []
    for entry in os.listdir('/proc'):
        if not entry.isdigit() or int(entry) in skip:
            continue
        try:
            raw = open('/proc/%s/cmdline' % entry, 'rb').read()
        except OSError:
            continue
        cmdline = raw.rstrip(b'\0').replace(b'\0', b' ').decode(errors='replace')
        if cmdline and pattern.search(cmdline) and alive(int(entry)):
            found.append(int(entry))
    return sorted(found)


def tail(path, n):
    if not path or n <= 0 or not os.path.exists(path):
        return
    lines = [line for line in open(path, errors='replace').read().splitlines() if line.strip()]
    for line in lines[-n:]:
        print('    ' + line[:300])


def resume_command(argv, timeout_left, offset):
    """argv with --timeout and --offset replaced, and --from-start dropped."""
    out = ['tools/wait.py']
    skip_next = False
    for arg in argv:
        if skip_next:
            skip_next = False
            continue
        name = arg.split('=', 1)[0]
        if name in ('--timeout', '--offset'):
            skip_next = '=' not in arg
            continue
        if name == '--from-start':
            continue
        out.append(arg)
    out += ['--timeout', '%.0f' % max(timeout_left, 1)]
    if offset is not None:
        out += ['--offset', str(offset)]
    return shlex.join(out)


def main(argv):
    # No abbreviations: resume_command rewrites --timeout and --offset by their full names.
    ap = argparse.ArgumentParser(allow_abbrev=False, description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('--file')
    ap.add_argument('--until')
    ap.add_argument('--fail')
    ap.add_argument('--pid', type=int)
    ap.add_argument('--match')
    ap.add_argument('--exists')
    ap.add_argument('--timeout', type=float, default=540)
    ap.add_argument('--cap', type=float, default=DEFAULT_CAP_SECONDS,
                    help='seconds one call waits at most; 0 for no cap')
    ap.add_argument('--tail', type=int, default=5)
    ap.add_argument('--from-start', action='store_true')
    ap.add_argument('--offset', type=int, help='byte of --file to search from')
    a = ap.parse_args(argv)
    if not (a.until and a.file) and a.pid is None and not a.match and not a.exists:
        ap.error('give --file with --until, or --pid, or --match, or --exists')
    if a.pid is not None and a.match:
        ap.error('give --pid or --match, not both')
    until = re.compile(a.until) if a.until else None
    fail = re.compile(a.fail) if a.fail else None
    start = time.monotonic()
    call_limit = a.timeout if a.cap <= 0 else min(a.timeout, a.cap)
    pos = 0
    if a.offset is not None:
        pos = a.offset
    elif a.file and not a.from_start and os.path.exists(a.file):
        pos = os.path.getsize(a.file)
    pending = b''

    def done(ok, what, status, show_tail):
        print('[%s] %s (%.0f s)' % ('ok' if ok else 'FAIL', what, time.monotonic() - start))
        if show_tail:
            tail(a.file, a.tail)
        return status

    pids = []
    if a.pid is not None:
        pids = [a.pid]
    elif a.match:
        pids = matching(re.compile(a.match))
        if not pids:
            return done(False, 'no running process matches %r' % a.match, 1, False)
        shown = ' '.join(str(p) for p in pids[:10]) + (' ...' if len(pids) > 10 else '')
        print('[wait] %d process(es) match: %s' % (len(pids), shown))

    while True:
        if a.file and (until or fail) and os.path.exists(a.file):
            if os.path.getsize(a.file) < pos:
                pos = 0  # truncated or replaced
            with open(a.file, 'rb') as f:
                f.seek(pos)
                chunk = f.read()
                pos = f.tell()
            lines = (pending + chunk).split(b'\n')
            pending = lines.pop()
            for line in (raw.decode(errors='replace') for raw in lines):
                if fail and fail.search(line):
                    return done(False, 'failure line: ' + line.strip()[:200], 1, True)
                if until and until.search(line):
                    return done(True, line.strip()[:200], 0, False)
        if a.exists and os.path.exists(a.exists):
            return done(True, a.exists + ' exists', 0, False)
        if pids and not any(alive(p) for p in pids):
            what = 'process %d' % pids[0] if len(pids) == 1 else '%d processes' % len(pids)
            if until:
                return done(False, '%s ended without the awaited line' % what, 1, True)
            return done(True, what + ' ended', 0, bool(a.file))
        elapsed = time.monotonic() - start
        if elapsed >= a.timeout:
            return done(False, 'timed out after %.0f s' % a.timeout, 124, True)
        if elapsed >= call_limit:
            # The unfinished partial line is searched again on resume.
            offset = pos - len(pending) if a.file and (until or fail) else None
            print('[waiting] still waiting after %.0f s of %.0f; resume: %s'
                  % (elapsed, a.timeout, resume_command(argv, a.timeout - elapsed, offset)))
            return STILL_WAITING
        time.sleep(0.2)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
