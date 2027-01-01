"""The oracle (check.py's test, or a --cmd command), the baseline run of each oracle on
the unmodified tree, and the verdicts read from an oracle's output."""
import os
import re
import subprocess
import sys
import time

from . import apply
from . import callers
from . import contain
from . import skipping
from . import verdicts


def oracle_env():
    # VTR_HISTORY: what the oracle runs is a mutant's, no result of the test
    # (tools/ci/history/record.py); this run records the verdicts.
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
    env['VTR_HISTORY'] = '0'
    env.pop('VTR_SEED', None)  # one seed of a sim::search may miss what another finds
    env.pop('VTR_SEEDS', None)  # and so may others than the test's own
    return env


def run_oracle(m, preset, path, timeout, root):
    """(output, exit status) of the mutation's oracle: check.py's test, or its command,
    run from `root`. `path` is the mutated file (None for the baseline run)."""
    if m.get('cmd'):
        if path and path.endswith('.py'):
            with open(path, encoding='utf-8') as f:
                source = f.read()
            try:
                compile(source, path, 'exec')
            except SyntaxError as e:
                return 'mutate: [FAIL] build: the mutant does not compile: %s\n' % e, 1
        try:
            p = contain.run(m['cmd'], timeout, cwd=root, env=oracle_env())
        except subprocess.TimeoutExpired:
            return 'check.py: timed out after %d s\n' % timeout, 124
        return p.stdout + p.stderr, p.returncode
    # --full: a mutant in a core header may rebuild more than check.py builds unasked.
    cmd = [sys.executable, os.path.join(root, 'tools', 'check.py'), 'test', '--full', '-p',
           preset, m['test']] + ([m['filter']] if m.get('filter') else [])
    p = contain.run(cmd, cwd=root, env=oracle_env())
    return p.stdout + p.stderr, p.returncode


# A "cmd" oracle's limit when neither the entry nor --timeout gives one.
DEFAULT_TIMEOUT = 300
# A mutant's run of a script oracle is cut at SCALE times its baseline time, but never
# under FLOOR seconds (a loaded machine runs a quick oracle a few times slower) nor over
# the limit an explicit one would have been: a mutant that makes a test slow (unittest
# diffing a 40,000-element list) is then a hang in seconds, not after five minutes.
SCALE = 5
FLOOR = 20
# Words of a command that builds: its mutant's run may rebuild what the baseline found
# built, so its baseline time says nothing about the mutant's.
BUILDS = re.compile(r'(?:^|[\s/;&|(])(?:check\.py|ci\.sh|cmake|ctest|ninja|make|qemu_run\.py)'
                    r'(?=$|[\s;&|)])')
SCRIPT = ('.py', '.sh')


def builds(m):
    """Whether the entry's oracle builds programs from the mutated sources."""
    return not m.get('cmd') or bool(BUILDS.search(m['cmd']))


def limit(m, timeout, baseline_s):
    """The seconds a mutant's "cmd" oracle may run: the entry's "timeout", else an explicit
    --timeout (`timeout`), else the default, cut to SCALE times the oracle's baseline time
    (`baseline_s`, None if it did not run) with a floor of FLOOR, when the mutated file is
    a script the oracle runs as it is and the command builds nothing."""
    if m.get('timeout'):
        return m['timeout']
    if timeout:
        return timeout
    if (baseline_s is not None and m['file'].endswith(SCRIPT)
            and not BUILDS.search(m.get('cmd') or '')):
        return min(DEFAULT_TIMEOUT, max(FLOOR, int(SCALE * baseline_s + 1)))
    return DEFAULT_TIMEOUT


SHOWN = 40  # lines of an oracle's output that --show-output prints


def test_output(m, preset, root, since):
    """What the tests of a "test" entry printed, from the logs check.py wrote at or after
    `since` (a time.time()): it prints no output of a test that passes."""
    out = ''
    for name in m['test'].split(','):
        path = os.path.join(root, 'build', 'logs', '%s-test-%s.log' % (preset, name))
        try:
            if os.path.getmtime(path) >= since:
                with open(path, encoding='utf-8', errors='replace') as f:
                    out += f.read()
        except OSError:
            pass
    return out


def build_error(out):
    """The first error of the build that failed in the oracle's output, or ''."""
    at = BUILD_FAILED.search(oracle_text(out))
    lines = oracle_text(out)[at.start():].splitlines() if at else ['']
    # check.py's excerpt follows its line, indented; run_oracle's line holds a .py file's.
    after = [l.strip() for l in lines[1:] if l.startswith('    ')]
    errors = [l for l in after if 'error' in l.lower()] or after or \
        lines[0].partition('does not compile: ')[2:]
    return errors[0][:200]


def mutate(m, preset, tree, timeout=None, index=None, quiet=False, times=None, log=None,
           book=verdicts.NoBook(), show=False):
    """Runs the mutant's oracle and prints its line; returns its verdict. `timeout` is an
    explicit --timeout or None; `times` ({oracle key: seconds}) the baselines' times; `log`
    (a times.Recorder) gets the time of a mutant that has a verdict, `book` (a verdicts.Book)
    the verdict; `show` prints the end of the oracle's output when the entry did not pass."""
    label = apply.label_of(m, tree.root, index)
    base = (times or {}).get(oracle_key(m, preset, timeout))
    seconds = limit(m, timeout, base)
    start, clock = time.monotonic(), time.time()
    got, why = apply.with_mutant(m, tree, lambda path: run_oracle(
        m, m.get('preset') or preset, path, seconds, tree.root))
    if got is None:
        print('[INVALID] %s: %s' % (label, why))
        book.add(m, 'invalid', why)
        return 'invalid'
    took = time.monotonic() - start
    verdict, why = classify(*got, by_check=not m.get('cmd'))
    if why == NOT_BUILT and build_error(got[0]):
        why += ': ' + build_error(got[0])
    if log and verdict != 'invalid':
        log.mutant(m, took)
    elif log:
        log.untimed()
    if verdict == 'invalid' and 'timed out' in why and seconds != limit(m, timeout, None):
        why += ' (the limit, %d s, is %d times its baseline\'s %.1f s, at least %d s; ' \
               '--timeout S sets it)' % (seconds, SCALE, base, FLOOR)
    verdict = report(verdict, why, label, m, quiet)
    if verdict == 'survived':
        original, _ = apply.original_of(m, tree.root)  # it is back in its place
        for line in callers.told(m, tree.root, apply.entry_path(m, tree.root)[0],
                                 original.decode()) if original else ():
            print('    ' + line)
    out = got[0]
    if verdict in verdicts.FAILED:
        if not m.get('cmd'):
            out += test_output(m, m.get('preset') or preset, tree.root, clock)
        if show:
            for line in out.rstrip().splitlines()[-SHOWN:] or ['(the oracle printed nothing)']:
                print('    | ' + line)
    book.add(m, verdict, why, took, out)
    return verdict


def report(verdict, why, label, m, quiet=False):
    """Prints the mutation's line and returns its verdict: 'killed', 'survived',
    'invalid', or, for an entry marked "expect": "survives", 'expected' (it survived) or
    'unexpected' (it was killed). `quiet` leaves out the `[killed]` line."""
    oracle = m.get('cmd') or m.get('test')
    expected = m.get('expect') == 'survives'
    if verdict == 'invalid':
        print('[INVALID] %s: %s' % (label, why))
    elif verdict == 'survived' and expected:
        print('[survives] %s: expected (%s still passes)' % (label, oracle))
        return 'expected'
    elif verdict == 'survived':
        print('[SURVIVED] %s: %s still passes' % (label, oracle))
    elif expected:
        print('[KILLED, expected to survive] %s: %s fails now; drop "expect"' % (label, oracle))
        return 'unexpected'
    elif not quiet:
        print('[killed] %s' % label)
    return verdict


NO_RUN = ', %d of them without a run on this machine'


def summarize(results, spec=None, left=0, skipped=0, here=0, never=0):
    """Prints the run's summary line (with `spec`, that spec's, printed as it finishes so a
    run cut short keeps it), which says how many entries --since left out (`left`), how many of
    these --near-hunks left out though no run on this machine is known (`never`), and how many
    --skip-proven did not run (`skipped`) and have an oracle that skips here (`here`); 0
    when every entry that ran passed."""
    killed = results.count('killed')
    passed = killed + results.count('expected')
    extra = ''
    if passed != len(results):
        extra = ' (%d survived, %d invalid, %d killed but expected to survive)' % (
            results.count('survived'), results.count('invalid'), results.count('unexpected'))
    expected = results.count('expected')
    print('mutate: %s%d of %d killed%s%s%s%s%s' % (
        spec + ': ' if spec else '', killed, len(results),
        ', %d expected survivor(s)' % expected if expected else '', extra,
        '; %d not run, proven at this code' % skipped if skipped else '',
        '; %d NOT RUN, their oracle skips here' % here if here else '',
        '; %d left out%s' % (left, NO_RUN % never if never else '') if left else ''))
    return 0 if passed == len(results) else 1


# ---- the baseline ----------------------------------------------------------------------

def oracle_key(m, preset, timeout):
    if m.get('cmd'):
        return ('cmd', m['cmd'], m.get('timeout') or timeout)
    return ('test', m['test'], m.get('filter') or '', m.get('preset') or preset)


def baseline(muts, preset, timeout, root, seen=None, times=None, log=None, before=None):
    """Runs each distinct oracle of `muts` once on the unmodified tree; prints a line for
    each that does not pass, and returns how many failed. One that skips on this machine
    (a tool it needs is missing) is none of these: its verdict is SKIPS, and its entries
    cannot be judged here. `seen` ({oracle: verdict})
    carries the oracles an earlier call ran (another spec's): they are not run again, and
    one that failed then counts again. `times` ({oracle: seconds}), when given, gets each
    run's time, from which `limit` scales a mutant's; `log` (a times.Recorder) that of each
    run that passed. `before` is called before each run and may raise."""
    seen = {} if seen is None else seen
    keys = []
    for m in muts:
        key = oracle_key(m, preset, timeout)
        if key in keys:
            continue
        keys.append(key)
        if key in seen:
            continue
        if before:
            before()
        start, clock = time.monotonic(), time.time()
        out, status = run_oracle(m, m.get('preset') or preset, None, m.get('timeout')
                                 or timeout or DEFAULT_TIMEOUT, root)
        took = time.monotonic() - start
        if times is not None:
            times[key] = took
        verdict, why = classify(out, status, by_check=not m.get('cmd'))
        if log and verdict == 'survived':
            log.baseline(m, took, out)
        if why in SKIP_WHYS:
            verdict = SKIPS
        seen[key] = verdict
        name = m.get('cmd') or m['test'] + (' "%s"' % m['filter'] if m.get('filter') else '')
        if verdict == SKIPS:
            if not m.get('cmd'):  # check.py's own lines need not name the case
                out += test_output(m, m.get('preset') or preset, root, clock)
            print('[SKIPS HERE] %s: %s on the unmodified tree: %s' % (
                name, why, skip_reason(out) or 'it does not say why'))
            for line in skipping.proposal(
                    m, out, sum(oracle_key(n, preset, timeout) == key for n in muts), root):
                print(line)
        elif verdict != 'survived':
            tail = ' | '.join(l.strip() for l in out.strip().splitlines()[-3:])
            print('[BASELINE FAILS] %s: %s on the unmodified tree%s' % (
                name, why or 'it fails', (': ' + tail[:300]) if tail else ''))
    bad = sum(1 for k in keys if seen[k] not in ('survived', SKIPS))
    here = sum(1 for k in keys if seen[k] == SKIPS)
    print('mutate: baseline: %d oracle(s), %d fail on the unmodified tree%s' % (
        len(keys), bad, ', %d skip here' % here if here else ''))
    return bad


# ---- the verdicts ----------------------------------------------------------------------

# A failure that is not the test failing proves nothing about the test. A timeout is
# check.py's own (`check.py: timed out after N s`) or ctest's (`***Timeout`): a test's
# output may say "timed out after" itself (curl's "Operation timed out after 5002
# milliseconds" in a test that fails through it; review M4RR-7), which is a failed check.
NOT_BUILT = 'the mutant did not build'
TEST_SKIPPED = 'the test skipped'
ALL_SKIPPED = 'every test the command ran was skipped'
SKIP_WHYS = (TEST_SKIPPED, ALL_SKIPPED)
SKIPS = 'skips'  # the baseline's verdict on an oracle that skips on this machine
INVALID_MARKERS = (('no ctest test named', 'no such test'),
                   ('FILTER only applies', 'FILTER on a script test'),
                   ('FILTER applies to one', 'FILTER with several tests'),
                   ('no test case ran', 'the filter matches no test case'),
                   # Also for a "cmd" that calls check.py: its refusal is no failed test.
                   ('[REFUSED] ', 'check.py refused the build, so no test ran'),
                   ('SKIPPED', TEST_SKIPPED),
                   ('check.py: timed out after',
                    'the run timed out (a hang is not a failed check)'),
                   ('***Timeout', 'the run timed out (a hang is not a failed check)'),
                   # A --cmd oracle that is a unittest run.
                   ('NO TESTS RAN', 'the command ran no test'))
# check.py's `[FAIL] build linux-gcc`, not ci.sh's `[FAIL] build-test P` in a test's output.
BUILD_FAILED = re.compile(r'\[FAIL\] (build|configure)(?![-\w])')
# A signal that a check cannot send its own test: someone ended the oracle, or the kernel did
# when memory ran out. In check.py's words for a test it ran, or as the exit status of the
# oracle's process (contain.run's, or a shell's for the program under it).
ENDED = re.compile(r'check\.py: the test was ended by (SIG\w+)')
ENDED_STATUS = {128 + 9: 'SIGKILL', 128 + 15: 'SIGTERM'}
# Why a test skipped: a script's `SKIP: why`, the harness's `skipped: why`.
SKIP_REASON = re.compile(r'\b(?:SKIP|skipped): *(\S.*)')
TEST_FAILED = re.compile(r'^\[FAIL\] test ', re.M)  # its line for a test that ran and failed
UNITTEST_RAN = re.compile(r'^Ran (\d+) tests? in ', re.M)
UNITTEST_SKIPPED = re.compile(r'\bskipped=(\d+)')
# A unittest run's failure reports: from a `====` separator to the `----` line before its
# `Ran N tests` line. Their messages may quote a marker (a test of this tool asserting on
# a timeout line), which is the test's text, not the oracle's.
UNITTEST_REPORTS = re.compile(r'^={70}\n.*?(?=^-{70}\nRan \d+ tests? in )', re.M | re.S)


def oracle_text(out):
    """`out` without the failure reports of the unittest runs in it."""
    return UNITTEST_REPORTS.sub('', out)


def skip_reason(out):
    """Why the oracle's test skipped, in its own words; '' when it does not say."""
    m = SKIP_REASON.search(oracle_text(out))
    return m.group(1).strip()[:200] if m else ''


def classify(out, returncode, by_check=False):
    """('killed' | 'survived' | 'invalid', why) for check.py's (or a --cmd command's)
    output and exit status. The markers are not read inside a unittest failure report.
    `by_check`: check.py ran the oracle (an entry's "test"), and it names each test that
    fails, so a failure without that line (a refusal, a usage error, a crash) is no
    verdict: the test did not run."""
    own = oracle_text(out)
    if BUILD_FAILED.search(own):
        return 'invalid', NOT_BUILT
    for marker, why in INVALID_MARKERS:
        if marker in own:
            return 'invalid', why
    ended = ENDED.search(own)
    signal = ended.group(1) if ended else ENDED_STATUS.get(returncode)
    if signal:
        return 'invalid', '%s ended the test: someone sent it, or memory ran out; no check ' \
                          'failed' % signal
    ran = UNITTEST_RAN.search(out)
    if ran:
        skipped = UNITTEST_SKIPPED.search(out[ran.end():])
        if int(ran.group(1)) == 0:
            return 'invalid', 'the command ran no test'
        if skipped and int(skipped.group(1)) >= int(ran.group(1)):
            return 'invalid', ALL_SKIPPED
    if returncode == 0:
        return 'survived', ''
    if by_check and not TEST_FAILED.search(own):
        return 'invalid', 'check.py ended with status %d and ran no test' % returncode
    return 'killed', ''


def self_test():
    cases = [
        # M4RR-7: a composition test that fails through curl's own timeout is killed.
        ('[FAIL] test linux-gcc m1_linux_tap_https (32.0 s)\n    M1 FAILED: curl '
         'http://192.168.100.77/: curl: (28) Operation timed out after 5002 milliseconds\n', 1,
         'killed'),
        ('[FAIL] test linux-gcc x (60.0 s)\n    check.py: timed out after 60 s\n', 124, 'invalid'),
        ('1/1 Test #7: m1_sim ......***Timeout 900.01 sec\n', 8, 'invalid'),
        ('[FAIL] build linux-gcc (3.0 s)\n', 1, 'invalid'),
        ('[FAIL] configure linux-gcc (3.0 s)\n', 1, 'invalid'),
        # A unittest oracle whose assertion quotes ci.sh's stage line: the test failed.
        ("F\nAssertionError: 'ci: [FAIL] build-test b' not found\n---\nRan 1 test in 0.1s\n"
         '\nFAILED (failures=1)\n', 1, 'killed'),
        ('[FAIL] test linux-gcc x: every matching case was SKIPPED\n', 1, 'invalid'),
        ('[ok] test linux-gcc x (1.0 s)\n', 0, 'survived'),
        ('[FAIL] test linux-gcc x (1.0 s)\n    a.cpp:3: check failed\n', 1, 'killed'),
        # --cmd oracles: a unittest run.
        ('F.\nFAIL: test_x\n---\nRan 2 tests in 0.01s\n\nFAILED (failures=1)\n', 1, 'killed'),
        ('..\n---\nRan 2 tests in 0.01s\n\nOK\n', 0, 'survived'),
        ('---\nRan 0 tests in 0.000s\n\nNO TESTS RAN\n', 5, 'invalid'),
        ('ss\n---\nRan 2 tests in 0.00s\n\nOK (skipped=2)\n', 0, 'invalid'),
        ('s.\n---\nRan 2 tests in 0.00s\n\nOK (skipped=1)\n', 0, 'survived'),
        ('mutate: [FAIL] build: the mutant does not compile: x\n', 1, 'invalid'),
        ('check.py: timed out after 300 s\n', 124, 'invalid'),
        # A unittest failure report quoting the timeout line: the test failed.
        ('F.\n' + '=' * 70 + '\nFAIL: test_t (m.T.test_t)\n' + '-' * 70 + '\nTraceback:\n'
         "AssertionError: 'x' not found in 'check.py: timed out after 1 s'\n\n" + '-' * 70
         + '\nRan 2 tests in 1.0s\n\nFAILED (failures=1)\n', 1, 'killed'),
        # The same line outside the report is the oracle's.
        ('check.py: timed out after 1 s\n' + '-' * 70 + '\nRan 2 tests in 1.0s\n\nOK\n', 124,
         'invalid'),
        # A signal from outside ended the test; a crash of its own (SIGSEGV) is a failure.
        ('[FAIL] test linux-gcc x (3.0 s)\n    check.py: the test was ended by SIGKILL, not by '
         'a failed check\n', 1, 'invalid'),
        ('', 137, 'invalid'), ('', 143, 'invalid'), ('', 139, 'killed'),
    ]
    bad = 0
    for out, rc, want in cases:
        got = classify(out, rc)[0]
        if got != want:
            print('mutate self-test: %r (status %d): %s, expected %s' % (out[:70], rc, got, want))
            bad += 1
    print('mutate self-test: %d of %d cases ok' % (len(cases) - bad, len(cases)))
    return 1 if bad else 0
