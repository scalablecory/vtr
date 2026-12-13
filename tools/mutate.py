#!/usr/bin/env python3
"""Mutation check: does a test fail when the behaviour it claims to test is broken?

    tools/mutate.py FILE --from OLD --to NEW TEST [FILTER] [-p PRESET]
    tools/mutate.py --spec MUTATIONS.json [-p PRESET]
    tools/mutate.py --restore
    tools/mutate.py --self-test    the verdict rules on sample outputs (ci.sh deps)

Each mutation replaces OLD (which must occur exactly once in FILE) by NEW, runs
`tools/check.py test TEST [FILTER]`, and puts FILE back byte for byte, whatever happens
(a failure, a timeout, Ctrl-C). A spec is a JSON list of
{"file", "from", "to", "test", "filter" (optional), "why" (optional)}.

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


def mutate(m, preset):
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
        cmd = [sys.executable, os.path.join(ROOT, 'tools', 'check.py'), 'test', '-p', preset,
               m['test']] + ([m['filter']] if m.get('filter') else [])
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        out = p.stdout + p.stderr
    finally:
        with open(path, 'wb') as f:
            f.write(original)
        os.remove(saved_path(rel))
    verdict, why = classify(out, p.returncode)
    if verdict == 'invalid':
        print('[INVALID] %s: %s' % (label, why))
    elif verdict == 'survived':
        print('[SURVIVED] %s: %s still passes' % (label, m['test']))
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
                   ('***Timeout', 'the run timed out (a hang is not a failed check)'))


def classify(out, returncode):
    """('killed' | 'survived' | 'invalid', why) for check.py's output and exit status."""
    if '[FAIL] build' in out or '[FAIL] configure' in out:
        return 'invalid', 'the mutant did not build'
    for marker, why in INVALID_MARKERS:
        if marker in out:
            return 'invalid', why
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
    elif a.file and a.test and a.old is not None and a.new is not None:
        muts = [{'file': a.file, 'from': a.old, 'to': a.new, 'test': a.test,
                 'filter': a.filter}]
    else:
        ap.error('give FILE --from OLD --to NEW TEST [FILTER], or --spec')
    # A signal ends the run through the finally clauses, which restore the file.
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit(130))
    results = [mutate(m, a.preset) for m in muts]
    killed = results.count('killed')
    print('mutate: %d of %d killed%s' % (killed, len(results),
                                         '' if killed == len(results) else
                                         ' (%d survived, %d invalid)' % (
                                             results.count('survived'),
                                             results.count('invalid'))))
    return 0 if killed == len(results) else 1


if __name__ == '__main__':
    sys.exit(main())
