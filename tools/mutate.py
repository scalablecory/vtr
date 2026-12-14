#!/usr/bin/env python3
"""Mutation check: does a test fail when the behaviour it claims to test is broken?

    tools/mutate.py FILE --from OLD --to NEW TEST [FILTER] [-p PRESET]
    tools/mutate.py FILE --from OLD --to NEW --cmd 'COMMAND' [--timeout S]
    tools/mutate.py --spec MUTATIONS.json [-p PRESET]
    tools/mutate.py --restore
    tools/mutate.py --self-test    the verdict rules on sample outputs (ci.sh deps)

Each mutation replaces OLD (which must occur exactly once in FILE) by NEW, runs
`tools/check.py test TEST [FILTER]`, and puts FILE back byte for byte, whatever happens
(a failure, a timeout, Ctrl-C). A spec is a JSON list of
{"file", "from", "to", "test" or "cmd", "filter" (optional), "why" (optional),
"preset" (optional)}. An entry's "preset" overrides -p for that entry: for a behaviour
one compiler has and the default preset's lacks (Clang's frame elision on linux-clang).

`--cmd` (a spec's "cmd") makes any shell command the oracle, run from the repository
root: a Python tool's unit tests, for example
`--cmd 'python3 -m unittest -q tools/tests/test_docs_check.py'`. Its exit status is the
verdict. A mutant of a `.py` file that does not compile, a unittest run of no test
("NO TESTS RAN", "Ran 0 tests"), a run whose every test was skipped, and a run past
`--timeout` (default 300 s) are [INVALID].

One line per mutation:
  [killed]   the test failed against the broken code: it tests the behaviour
  [SURVIVED] the test passed against the broken code: it does not (fix the test)
  [INVALID]  OLD was not found once, or the mutant did not build (choose another mutation)
The exit status is 0 only if every mutation was killed. A failure that is not the test
failing (no such test, a filter matching nothing, a skip, a timeout) is [INVALID], not
[killed]. Text that starts with `-` is given as `--from=-x`.

The original of a file being mutated is kept in build/mutate/ until it is restored;
`--restore` puts back any left by a killed process. This replaces editing the source by
hand, running the test and editing it back (review 2026-12-09: about 60 such rounds in one
session, and one leftover diff).
"""
import argparse
import json
import os
import re
import signal
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
SAVE = os.path.join(ROOT, 'build', 'mutate')


def saved_path(rel):
    # '%' escapes itself and '/', so every path maps back exactly.
    return os.path.join(SAVE, rel.replace('%', '%25').replace('/', '%2F') + '.orig')


def restore_all():
    n = 0
    if os.path.isdir(SAVE):
        for f in os.listdir(SAVE):
            if f.endswith('.orig'):
                rel = f[:-5].replace('%2F', '/').replace('%25', '%')
                with open(os.path.join(SAVE, f), 'rb') as src:
                    data = src.read()
                with open(os.path.join(ROOT, rel), 'wb') as dst:
                    dst.write(data)
                os.remove(os.path.join(SAVE, f))
                print('restored ' + rel)
                n += 1
    return n


def run_oracle(m, preset, path, timeout):
    """(output, exit status) of the mutation's oracle: check.py's test, or its command."""
    if m.get('cmd'):
        if path.endswith('.py'):
            try:
                compile(open(path, encoding='utf-8').read(), path, 'exec')
            except SyntaxError as e:
                return 'mutate: [FAIL] build: the mutant does not compile: %s\n' % e, 1
        try:
            p = subprocess.run(m['cmd'], shell=True, cwd=ROOT, capture_output=True, text=True,
                               timeout=timeout)
        except subprocess.TimeoutExpired:
            return 'check.py: timed out after %d s\n' % timeout, 124
        return p.stdout + p.stderr, p.returncode
    cmd = [sys.executable, os.path.join(ROOT, 'tools', 'check.py'), 'test', '-p', preset,
           m['test']] + ([m['filter']] if m.get('filter') else [])
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    return p.stdout + p.stderr, p.returncode


def mutate(m, preset, timeout=300):
    rel = os.path.relpath(os.path.abspath(os.path.join(ROOT, m['file'])), ROOT)
    path = os.path.join(ROOT, rel)
    label = '%s: %s' % (rel, m.get('why') or ('%r -> %r' % (m['from'], m['to']))[:80])
    try:
        original = open(path, 'rb').read()
    except OSError as e:
        print('[INVALID] %s: %s' % (label, e))
        return 'invalid'
    text = original.decode()
    if text.count(m['from']) != 1:
        print('[INVALID] %s: the text to replace occurs %d times (must be once)'
              % (label, text.count(m['from'])))
        return 'invalid'
    os.makedirs(SAVE, exist_ok=True)
    with open(saved_path(rel), 'wb') as f:
        f.write(original)
    try:
        with open(path, 'wb') as f:
            f.write(text.replace(m['from'], m['to']).encode())
        out, status = run_oracle(m, m.get('preset') or preset, path, timeout)
    finally:
        with open(path, 'wb') as f:
            f.write(original)
        os.remove(saved_path(rel))
    verdict, why = classify(out, status)
    if verdict == 'invalid':
        print('[INVALID] %s: %s' % (label, why))
    elif verdict == 'survived':
        print('[SURVIVED] %s: %s still passes' % (label, m.get('cmd') or m['test']))
    else:
        print('[killed] %s' % label)
    return verdict


# A failure that is not the test failing proves nothing about the test. A timeout is
# check.py's own (`check.py: timed out after N s`) or ctest's (`***Timeout`): a test's
# output may say "timed out after" itself (curl's "Operation timed out after 5002
# milliseconds" in a test that fails through it; review M4RR-7), which is a failed check.
INVALID_MARKERS = (('no ctest test named', 'no such test'),
                   ('FILTER only applies', 'FILTER on a script test'),
                   ('FILTER applies to one', 'FILTER with several tests'),
                   ('no test case ran', 'the filter matches no test case'),
                   ('SKIPPED', 'the test skipped'),
                   ('check.py: timed out after', 'the run timed out (a hang is not a failed check)'),
                   ('***Timeout', 'the run timed out (a hang is not a failed check)'),
                   # A --cmd oracle that is a unittest run.
                   ('NO TESTS RAN', 'the command ran no test'))
UNITTEST_RAN = re.compile(r'^Ran (\d+) tests? in ', re.M)
UNITTEST_SKIPPED = re.compile(r'\bskipped=(\d+)')


def classify(out, returncode):
    """('killed' | 'survived' | 'invalid', why) for check.py's (or a --cmd command's)
    output and exit status."""
    if '[FAIL] build' in out or '[FAIL] configure' in out:
        return 'invalid', 'the mutant did not build'
    for marker, why in INVALID_MARKERS:
        if marker in out:
            return 'invalid', why
    ran = UNITTEST_RAN.search(out)
    if ran:
        skipped = UNITTEST_SKIPPED.search(out[ran.end():])
        if int(ran.group(1)) == 0:
            return 'invalid', 'the command ran no test'
        if skipped and int(skipped.group(1)) >= int(ran.group(1)):
            return 'invalid', 'every test the command ran was skipped'
    if returncode == 0:
        return 'survived', ''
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
    ]
    bad = 0
    for out, rc, want in cases:
        got = classify(out, rc)[0]
        if got != want:
            print('mutate self-test: %r (status %d): %s, expected %s' % (out[:70], rc, got, want))
            bad += 1
    print('mutate self-test: %d of %d cases ok' % (len(cases) - bad, len(cases)))
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('file', nargs='?')
    ap.add_argument('test', nargs='?')
    ap.add_argument('filter', nargs='?')
    ap.add_argument('--from', dest='old')
    ap.add_argument('--to', dest='new')
    ap.add_argument('--spec')
    ap.add_argument('--cmd', help='a shell command as the oracle, in place of TEST')
    ap.add_argument('--timeout', type=int, default=300, help='seconds, for --cmd')
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('-p', '--preset', default='linux-gcc')
    a = ap.parse_intermixed_args()  # FILE --from A --to B TEST: positionals around options
    if a.self_test:
        return self_test()
    if a.restore:
        print('%d file(s) restored' % restore_all())
        return 0
    if restore_all():
        print('(originals left by an interrupted run were restored first)')
    if a.spec:
        muts = json.load(open(a.spec))
        for m in muts:
            if not m.get('test') and not m.get('cmd'):
                ap.error('%s: a mutation of %s has neither "test" nor "cmd"'
                         % (a.spec, m.get('file')))
    elif a.file and a.cmd and a.old is not None and a.new is not None and not a.test:
        muts = [{'file': a.file, 'from': a.old, 'to': a.new, 'cmd': a.cmd}]
    elif a.file and a.test and not a.cmd and a.old is not None and a.new is not None:
        muts = [{'file': a.file, 'from': a.old, 'to': a.new, 'test': a.test,
                 'filter': a.filter}]
    else:
        ap.error('give FILE --from OLD --to NEW TEST [FILTER], FILE --from OLD --to NEW '
                 "--cmd 'COMMAND', or --spec")
    # A signal ends the run through the finally clauses, which restore the file.
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit(130))
    results = [mutate(m, a.preset, a.timeout) for m in muts]
    killed = results.count('killed')
    print('mutate: %d of %d killed%s' % (killed, len(results),
                                         '' if killed == len(results) else
                                         ' (%d survived, %d invalid)' % (
                                             results.count('survived'),
                                             results.count('invalid'))))
    return 0 if killed == len(results) else 1


if __name__ == '__main__':
    sys.exit(main())
