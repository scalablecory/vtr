"""Which tests are likely to run out of their time in the standalone build, said on linux-gcc, where
they run hours before it: `crypto_vault_runs` took 14 s there, and ran out of its 60 s in the
closing gate.

The standalone build is not optimized. How much longer its tests take was measured over 728 tests
in the logs of 1152 of their runs on one machine, against their times on linux-gcc: most take as
long, those that compute take 4 to 6 times as long. FACTOR is what told of one of the two tests
that ran out of their time (4 is too little for its 14 s, and the other took over 6 times as long).
It named 17 of the 728 tests, 13 of which never took half of their limit; so a test whose own time
in a standalone build is on record, in any checkout of this repository here, is judged by that."""
import glob
import os
import subprocess

import test_jobs

FACTOR = 5
ROOM = 2  # one test's time there was up to 2.2 times that of another run
LONG = 2  # seconds: what takes less is not looked at
NOT_THERE = {'netns', 'qemu', 'interop-runner'}  # what gate.standalone_steps leaves out


def recorded(root):
    """{test: its longest mean time, in seconds, in a standalone build of this repository's
    checkouts}."""
    p = subprocess.run(['git', 'worktree', 'list', '--porcelain'], cwd=root, capture_output=True,
                       text=True, check=False)
    checkouts = [l.partition(' ')[2] for l in p.stdout.splitlines() if l.startswith('worktree ')]
    times = {}
    for checkout in checkouts or [root]:
        for tree in glob.glob(os.path.join(glob.escape(checkout), 'build/standalone/*')):
            for test, (runs, seconds) in test_jobs.read_costs(tree).items():
                if runs:
                    times[test] = max(seconds, times.get(test, 0))
    return times


def late(times, properties, root):
    """[(test, its seconds, its limit there, its longest time there or None)] of the tests that will
    likely run out of their time, the longest first. `times`: {test: seconds on linux-gcc};
    `properties(names)`: {name: its ctest properties}, asked for the long ones alone."""
    long = sorted((t for t, secs in times.items() if secs >= LONG), key=lambda t: -times[t])
    given = properties(long) if long else {}
    limits = {t: given[t].get('TIMEOUT') for t in long
              if t in given and not test_jobs.labels(given[t]) & NOT_THERE}
    found = [t for t in long if limits.get(t) and times[t] * FACTOR > limits[t]]
    known = recorded(root) if found else {}
    return [(t, times[t], limits[t], known.get(t)) for t in found
            if t not in known or known[t] * ROOM > limits[t]]


def note(found):
    """The line for `late`'s answer, or None."""
    return found and '[note] likely over its time limit in the standalone build, whose code is ' \
        'not optimized (tests take up to %d times as long there): %s; shrink or split it, or ' \
        'give it a TIMEOUT' % (FACTOR, ', '.join('%s %.1f of %.0f s%s' % (
            t, secs, limit, ', %.0f s there before' % before if before else '')
            for t, secs, limit, before in found)) or None
