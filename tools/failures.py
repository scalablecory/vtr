"""The last line of a failed `check.py test` or `gate`: every step and test that failed, each with
its first failure. A run piped into `tail` once cut the failure off, and a red test stood for seven
hours; a gate's reader missed one failed test of its last lines and ran the gate three times.

What fails is noted where it is printed: by check.report for every step, by gate.note_failed for
each test of a ctest run. A step that printed its failure itself is noted by its name, by who called
it."""
import re

WITH_REASON = 10  # failures told with their reason; of more, the others by name alone
LONGEST = 160  # characters of one reason

found = []  # [(what failed, its first failure or '')] since `start`

# A line of the output of `ctest -V`: the test's number and what the test printed.
NUMBERED = re.compile(r'^(\d+): ?(.*)$')
# ctest's `    Start  7: tcp_test`.
STARTS = re.compile(r'^\s*Start\s+(\d+): (\S+)$', re.M)
# Lines of an excerpt that say what a reader has to do or how it went on, not what failed.
SAYS_NOTHING = re.compile(r'^(values:|failed tests: |log: |Test command: |Working Directory: |'
                          r'Environment variables:|\[ok\]|\[note\]|\[skip\]|\[run\]|'
                          r'check\.py: (peak resident size|the kernel killed)|#\d|\$ |'
                          r'UpdateCTestConfiguration|Test timeout computed)')
# One that names a failure: a check's, a script's, a sanitizer's, a compiler's or a lint finding.
# Without such a line it is the last one that is told, where a traceback has its error.
FAILS = re.compile(r'check failed|FAIL|panic|runtime error|ERROR|[Ee]rror:|[Tt]imed? ?out|'
                   r'the test (was ended|crashed)|needs formatting|^\S+\.\w+:\d+')


def start():
    """Forgets what failed before: one process may run several commands (a test of these tools)."""
    del found[:]


def note(what, why=''):
    found.append((what, why))


def first(lines):
    """The first failure in an excerpt: `lines` as check.report prints them. Those of a command that
    ends with such a line itself (the gate runs `check.py test`) give that line."""
    # Without the test's number, and a compiler's way out of the build folder.
    lines = [re.sub(r'^\d+: ', '', l.strip()).strip().removeprefix('../../') for l in lines]
    for line in reversed(lines):
        if line.startswith(('test: FAILED', 'gate: FAILED')):
            return line.partition('FAILED: ')[2] or line
    said = [l for l in lines if l and not SAYS_NOTHING.match(l)]
    line = next(filter(FAILS.search, said), said[-1] if said else '')
    # What a check compared stands on the line below it.
    below = lines[lines.index(line) + 1:][:1] if line else []
    if below and below[0].startswith('values:'):
        line += ' (%s)' % below[0]
    return shortened(line)


def shortened(text):
    return text if len(text) <= LONGEST else text[:LONGEST - 4] + ' ...'


def of_each(out):
    """{test: what it printed} of the output of one `ctest -V` over several tests."""
    names, said = dict(STARTS.findall(out)), {}
    for line in out.splitlines():
        m = NUMBERED.match(line)
        if m and m.group(1) in names:
            said.setdefault(names[m.group(1)], []).append(m.group(2))
    return {test: '\n'.join(lines) for test, lines in said.items()}


def told():
    """`found` on one line, every one of them."""
    return '; '.join(what + (': ' + why if why and i < WITH_REASON else '')
                     for i, (what, why) in enumerate(found))


def closing(command):
    """The last line of the `command` that failed."""
    return '%s: FAILED: %s' % (command, told())
