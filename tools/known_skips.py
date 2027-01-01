"""Which tests skipped in a ctest run, why, and whether that skip is known on this machine: used
by `check.py test` and `check.py gate` to tell a missing tool from a failure. A known skip is
still no pass.

tools/known_skips.json is the data: a machine by a name that says nothing of its owner, the
regular expression its kernel's release matches (`kernel`), and its `skips`. Each has regular
expressions for the `test`, for the `reason` in the test's own words and, where it matters, for
the `preset`, and a short `why`. A test that skips for any reason that no entry names, or that
gives none, is not known."""
import json
import os
import platform
import re

DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'known_skips.json')

START = re.compile(r'^\s*Start\s+(\d+): (\S+)$')
CTEST_SKIP = re.compile(r'^\s*\d+/\d+ Test\s+#(\d+): (\S+) \.+\*+Skipped')
OUTPUT = re.compile(r'^(\d+): (.*)$')
# A script's `SKIP: why`, the harness's `skipped: why` and `SKIPPED: case`, and unittest's sum.
REASON = re.compile(r'\b(?:SKIP|skipped): *(\S.*)')
CASE = re.compile(r'^SKIPPED: |^OK \(.*\bskipped=')
# What a test, or ctest about it, says when not all of it ran, though it ended with 0. ctest's
# -V puts the test's number before each of its lines. "Not Run" is ctest's of a disabled test.
NOT_WHOLE = re.compile(r'\*\*\*(?:Skipped|Not Run)|\btests? skipped|, \d+ skipped$|'
                       r'^(?:\d+: )?(?:SKIPPED: |SKIP: |OK \(.*\bskipped=)', re.M)


# ctest's options beside --output-junit: of a test that passed it keeps 1 KiB from the start, and
# the sums stand at the end.
JUNIT_OUTPUT = ['--test-output-size-passed', '4096', '--test-output-truncation', 'middle']


def junit_skipped(case):
    """Whether the `testcase` of ctest's JUnit file, which ended with 0, skipped something."""
    said = case.find('system-out')
    return said is not None and bool(NOT_WHOLE.search(said.text or ''))


def here(path=DATA, release=None):
    """The known skips of the machine whose kernel's release is `release` (this one's)."""
    release = platform.release() if release is None else release
    with open(path, encoding='utf-8') as f:
        machines = json.load(f)
    return [s for m in machines.values() if re.search(m['kernel'], release, re.I)
            for s in m['skips']]


def skipped(out):
    """{test: its reasons} of the tests that skipped, whole or in part, in the output of
    `ctest -V`."""
    names, reasons, found = {}, {}, set()
    for line in out.splitlines():
        m = START.match(line) or CTEST_SKIP.match(line)
        if m:
            names[m.group(1)] = m.group(2)
            if m.re is CTEST_SKIP:
                found.add(m.group(1))
            continue
        m = OUTPUT.match(line)
        if not m:
            continue
        number, text = m.groups()
        if CASE.match(text):
            found.add(number)
        why = REASON.search(text)
        if why:
            reasons.setdefault(number, []).append(why.group(1).strip())
    return {names[n]: reasons.get(n, []) for n in sorted(found, key=int) if n in names}


def why_known(preset, test, reasons, known):
    """Why this machine is known to skip `test` for every one of `reasons`, or None."""
    found = []
    for reason in reasons:
        why = next((k['why'] for k in known if re.search(k['test'], test)
                    and re.search(k.get('preset', ''), preset)
                    and re.search(k['reason'], reason)), None)
        if why is None:
            return None
        found.append(why)
    return ', '.join(dict.fromkeys(found)) or None


def why(preset, test, out, known):
    """Why this machine is known to skip `test`, or None; `out` is the output of `ctest -V` on it
    alone, or of its program."""
    reasons = skipped(out).get(test)
    if reasons is None:
        reasons = [m.group(1).strip() for m in map(REASON.search, out.splitlines()) if m]
    return why_known(preset, test, reasons, known)


def split(preset, out, known):
    """({test: why it is known}, {test: its reasons} of the others) that skipped in `out`."""
    expected, others = {}, {}
    for test, reasons in skipped(out).items():
        why = why_known(preset, test, reasons, known)
        if why:
            expected[test] = why
        else:
            others[test] = reasons
    return expected, others
