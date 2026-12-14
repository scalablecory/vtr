#!/usr/bin/env python3
"""Mutation check: does a test fail when the behaviour it claims to test is broken?

    tools/mutate.py FILE --from OLD --to NEW TEST [FILTER] [-p PRESET]
    tools/mutate.py FILE --from OLD --to NEW --cmd 'COMMAND' [--timeout S]
    tools/mutate.py --spec MUTATIONS.json [--since REV] [-p PRESET]
    tools/mutate.py --check-spec [SPEC...]   (or --spec F --check): no build
    tools/mutate.py FILE --from OLD --to NEW TEST|--cmd C --append-to SPEC --why TEXT
    tools/mutate.py --restore
    tools/mutate.py --self-test    the verdict rules on sample outputs (ci.sh deps)

Each mutation replaces OLD (which must occur exactly once in FILE) by NEW, runs
`tools/check.py test TEST [FILTER]`, and puts FILE back byte for byte, whatever happens
(a failure, a timeout, Ctrl-C). A spec is a JSON list of
{"file", "from", "to", "test" or "cmd", "filter" (optional), "why" (optional),
"preset" (optional), "timeout" (optional, seconds, for "cmd"), "expect" (optional)}. An
entry's "preset" overrides -p for that entry: for a behaviour one compiler has and the
default preset's lacks (Clang's frame elision on linux-clang). `"expect": "survives"`
records a mutant no test can kill (an unreachable defensive line; its "why" says why):
its survival is reported `[survives]` and counts as a pass, and its being killed fails
the run (`[KILLED, expected to survive]`: drop the field).

`--check-spec` validates specs without building: every entry has "file", "from", "to"
and "test" or "cmd"; its file exists; its `from` occurs exactly once there and differs
from its `to`; its "expect" is "survives" if present. One `[STALE]` line per problem,
exit 1 on any. With no SPEC it checks every tracked `*mutations.json` outside `plan/`
(review records there are snapshots of the code they reviewed); `ci.sh deps` runs it.
`--since REV` runs only the spec's entries that are not in its copy at REV (all of them
when the spec did not exist then). `--append-to SPEC` writes a single mutation's entry
(with `--why`) at the end of SPEC once it is killed, creating SPEC if needed.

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
The exit status is 0 only if every mutation was killed (or, marked "expect": "survives",
survived). A failure that is not the test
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
# VTR_MUTATE_SAVE moves it (the unit tests: a run of theirs must not restore the files of
# a real run in progress).
SAVE = os.environ.get('VTR_MUTATE_SAVE') or os.path.join(ROOT, 'build', 'mutate')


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
        out, status = run_oracle(m, m.get('preset') or preset, path,
                                 m.get('timeout') or timeout)
    finally:
        with open(path, 'wb') as f:
            f.write(original)
        os.remove(saved_path(rel))
    verdict, why = classify(out, status)
    return report(verdict, why, label, m)


def report(verdict, why, label, m):
    """Prints the mutation's line and returns its verdict: 'killed', 'survived',
    'invalid', or, for an entry marked "expect": "survives", 'expected' (it survived) or
    'unexpected' (it was killed)."""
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
    else:
        print('[killed] %s' % label)
    return verdict


def spec_problems(spec, entries, root=ROOT):
    """One line per problem in `entries` (a spec's parsed list), found without building."""
    if not isinstance(entries, list):
        return ['[STALE] %s: not a JSON list' % spec]
    out = []
    for i, m in enumerate(entries):
        where = '%s#%d' % (spec, i)

        def bad(why):
            out.append('[STALE] %s (%s): %s' % (where, m.get('file') if isinstance(m, dict)
                                                 else '?', why))
        if not isinstance(m, dict):
            bad('not an object')
            continue
        missing = [k for k in ('file', 'from', 'to') if not isinstance(m.get(k), str)]
        if missing:
            bad('no %s' % ', '.join('"%s"' % k for k in missing))
            continue
        if not m.get('test') and not m.get('cmd'):
            bad('neither "test" nor "cmd"')
        if 'expect' in m and m['expect'] != 'survives':
            bad('"expect" is %r; the only value is "survives"' % (m['expect'],))
        if m['from'] == m['to']:
            bad('"from" and "to" are the same')
        try:
            text = read_text(os.path.join(root, m['file']))
        except (OSError, UnicodeDecodeError) as e:
            bad('cannot read the file: %s' % e.__class__.__name__)
            continue
        n = text.count(m['from'])
        if n != 1:
            bad('"from" occurs %d times (must be once): %r' % (n, m['from'][:60]))
    return out


def read_text(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def tracked_specs(root=ROOT):
    """Every tracked `*mutations.json` outside plan/."""
    p = subprocess.run(['git', 'ls-files', '*mutations.json'], cwd=root,
                       capture_output=True, text=True, check=True)
    return [f for f in p.stdout.split() if not f.startswith('plan/')]


def check_specs(specs, root=ROOT):
    """Validates each spec; prints its problems and one summary line. 0 if none."""
    problems, count = [], 0
    for spec in specs:
        try:
            entries = json.loads(read_text(os.path.join(root, spec)))
        except (OSError, ValueError) as e:
            problems.append('[STALE] %s: cannot be read as JSON: %s' % (spec, e))
            continue
        count += len(entries) if isinstance(entries, list) else 0
        problems += spec_problems(spec, entries, root)
    for p in problems:
        print(p)
    print('mutate: check-spec: %d spec(s), %d entries, %d problem(s)'
          % (len(specs), count, len(problems)))
    return 1 if problems else 0


def entries_since(spec, entries, rev, root=ROOT):
    """The entries of `spec` not in its copy at `rev` (every one if it had none)."""
    rel = os.path.relpath(os.path.abspath(spec), root)
    p = subprocess.run(['git', 'show', '%s:%s' % (rev, rel)], cwd=root, capture_output=True,
                       text=True)
    return new_entries(entries, p.stdout if p.returncode == 0 else None)


def new_entries(entries, old_text):
    """The entries not in `old_text` (a spec's earlier JSON, or None when it had none)."""
    try:
        old = json.loads(old_text) if old_text is not None else []
    except ValueError:
        old = []
    return [m for m in entries if m not in old]


def append_entry(spec, entry):
    """Writes `entry` as the last element of the JSON list in `spec` (one line, the rest of
    the file untouched), or creates `spec` holding it. False if it is already there."""
    line = json.dumps(entry, ensure_ascii=False)
    if not os.path.exists(spec):
        with open(spec, 'w', encoding='utf-8') as f:
            f.write('[\n ' + line + '\n]\n')
        return True
    text = read_text(spec)
    entries = json.loads(text)
    if entry in entries:
        return False
    end = text.rindex(']')
    head = text[:end].rstrip()
    sep = '' if head.endswith('[') else ','
    with open(spec, 'w', encoding='utf-8') as f:
        f.write(head + sep + '\n ' + line + '\n' + text[end:])
    return True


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
# check.py's `[FAIL] build linux-gcc`, not ci.sh's `[FAIL] build-test P` in a test's output.
BUILD_FAILED = re.compile(r'\[FAIL\] (build|configure)(?![-\w])')
UNITTEST_RAN = re.compile(r'^Ran (\d+) tests? in ', re.M)
UNITTEST_SKIPPED = re.compile(r'\bskipped=(\d+)')


def classify(out, returncode):
    """('killed' | 'survived' | 'invalid', why) for check.py's (or a --cmd command's)
    output and exit status."""
    if BUILD_FAILED.search(out):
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
    ap.add_argument('--check', action='store_true',
                    help='with --spec: validate the spec without building')
    ap.add_argument('--check-spec', nargs='*', metavar='SPEC',
                    help='validate specs without building (default: every tracked one)')
    ap.add_argument('--since', metavar='REV', help='with --spec: only entries added since REV')
    ap.add_argument('--append-to', metavar='SPEC',
                    help='write a single killed mutation into SPEC (needs --why)')
    ap.add_argument('--why', help="the entry's why, for --append-to")
    ap.add_argument('--cmd', help='a shell command as the oracle, in place of TEST')
    ap.add_argument('--timeout', type=int, default=300, help='seconds, for --cmd')
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('-p', '--preset', default='linux-gcc')
    a = ap.parse_intermixed_args()  # FILE --from A --to B TEST: positionals around options
    if a.self_test:
        return self_test()
    if a.check_spec is not None:
        return check_specs(a.check_spec or tracked_specs())
    if a.check:
        if not a.spec:
            ap.error('--check needs --spec')
        return check_specs([os.path.relpath(os.path.abspath(a.spec), ROOT)])
    if a.restore:
        print('%d file(s) restored' % restore_all())
        return 0
    if a.since and not a.spec:
        ap.error('--since needs --spec')
    if a.append_to and (a.spec or not a.why):
        ap.error('--append-to takes a single mutation (not --spec) and --why')
    if restore_all():
        print('(originals left by an interrupted run were restored first)')
    if a.spec:
        muts = json.loads(read_text(a.spec))
        for m in muts:
            if not m.get('test') and not m.get('cmd'):
                ap.error('%s: a mutation of %s has neither "test" nor "cmd"'
                         % (a.spec, m.get('file')))
        if a.since:
            if subprocess.run(['git', 'rev-parse', '--verify', '-q', a.since + '^{commit}'],
                              cwd=ROOT, capture_output=True).returncode != 0:
                ap.error('--since: %s is not a commit' % a.since)
            muts = entries_since(a.spec, muts, a.since)
            print('mutate: %d entr%s added since %s' % (len(muts), 'y' if len(muts) == 1
                                                        else 'ies', a.since))
    elif a.file and a.cmd and a.old is not None and a.new is not None and not a.test:
        muts = [{'file': a.file, 'from': a.old, 'to': a.new, 'cmd': a.cmd}]
    elif a.file and a.test and not a.cmd and a.old is not None and a.new is not None:
        muts = [{'file': a.file, 'from': a.old, 'to': a.new, 'test': a.test}]
        if a.filter:
            muts[0]['filter'] = a.filter
    else:
        ap.error('give FILE --from OLD --to NEW TEST [FILTER], FILE --from OLD --to NEW '
                 "--cmd 'COMMAND', or --spec")
    # A signal ends the run through the finally clauses, which restore the file.
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit(130))
    results = []
    for m in muts:
        results.append(mutate(m, a.preset, a.timeout))
        sys.stdout.flush()
    if a.append_to and results == ['killed']:
        m = dict(muts[0], file=os.path.relpath(os.path.abspath(muts[0]['file']), ROOT),
                 why=a.why)
        if append_entry(a.append_to, m):
            print('mutate: appended to %s' % a.append_to)
        else:
            print('mutate: %s already holds this entry' % a.append_to)
    elif a.append_to:
        print('mutate: not appended to %s: the mutation was not killed' % a.append_to)
    return summarize(results)


def summarize(results):
    """Prints the run's summary line; 0 when every entry passed."""
    killed = results.count('killed')
    passed = killed + results.count('expected')
    extra = ''
    if passed != len(results):
        extra = ' (%d survived, %d invalid, %d killed but expected to survive)' % (
            results.count('survived'), results.count('invalid'), results.count('unexpected'))
    expected = results.count('expected')
    print('mutate: %d of %d killed%s%s' % (killed, len(results),
                                           ', %d expected survivor(s)' % expected
                                           if expected else '', extra))
    return 0 if passed == len(results) else 1


if __name__ == '__main__':
    sys.exit(main())
