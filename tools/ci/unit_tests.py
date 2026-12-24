#!/usr/bin/env python3
"""Runs the tools' unit tests for `tools/ci.sh deps`: each file as `python3 -m unittest
discover -s tools/tests -p FILE` does, in a process of its own, several at a time.

  tools/ci/unit_tests.py              every tools/tests/test_*.py, and fails when a test
                                      opened a document of the checkout and its file is not
                                      in deps_reach.py's DOCUMENT_TESTS: a change of that
                                      document alone would leave the test out
  tools/ci/unit_tests.py --documents  only the DOCUMENT_TESTS, for a change of documents
  tools/ci/unit_tests.py --affected   only the files a change since origin/main can reach:
                                      each file whose last run here read a changed file
                                      (or listed a directory holding one), started a
                                      program whose reads are not seen, failed, or has no
                                      record; every file when git cannot tell what changed,
                                      in a CI run, or when tools/ci/ itself changed
  tools/ci/unit_tests.py --of FILE... only the test files that are, import or name one of
                                      these: before a commit (tools/commit_checks.py). A
                                      test that reaches one through another tool is left out

As many run at once as this process may use cores, at most 8. They share nothing but the
cores: every file, lock and port of a test is its own (a new one uses `tempfile` and port
0). The files that took longest last time start first (build/ci-logs/unit-tests.json). A
file that fails, or runs no test, prints its whole output as one block under its name.

What each file read, also through the Python programs it starts, is recorded by
tools/ci/opened/sitecustomize.py, and kept per file with its outcome in
build/ci-logs/unit-tests-reads.json for `--affected`. A file a test reads through a
program that is not Python (git, a shell script, a compiler) is not seen: such a test
is recorded as reading the whole checkout and always runs."""
import concurrent.futures
import glob
import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import deps_reach  # noqa: E402

OPENED = os.path.join(HERE, 'opened')
AT_ONCE = 8  # more gain nothing: the longest file is as long as the rest eight abreast
RAN = re.compile(r'^Ran (\d+) tests? in ', re.M)
SELECTOR = 'tools/ci/'  # a change here may change what is recorded or selected


def jobs(cores=None):
    """How many files run at once: the cores this process may use, at most AT_ONCE."""
    return min(AT_ONCE, cores or len(os.sched_getaffinity(0)))


def read_times(path):
    """{test file: its seconds in an earlier run}; {} when there is no such record."""
    try:
        with open(path) as f:
            times = json.load(f)
        return {k: float(v) for k, v in times.items()}
    except (OSError, ValueError, TypeError, AttributeError):
        return {}


def read_record(path):
    """{test file: {'passed', 'reads', 'dirs', 'whole'}} of earlier runs; {} without."""
    try:
        with open(path) as f:
            record = json.load(f)
        return record if isinstance(record, dict) else {}
    except (OSError, ValueError):
        return {}


def write_json(path, data):
    """Keeps DATA at PATH, whole or not at all; a run beside this one may write it too."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fd, new = tempfile.mkstemp(dir=os.path.dirname(path))
    with os.fdopen(fd, 'w') as f:
        json.dump(data, f, indent=1, sort_keys=True)
    os.replace(new, path)


def write_times(path, times):
    write_json(path, times)


def run_file(directory, name, env):
    """(status, tests run, seconds, output) of one test file, run in an empty directory:
    a program it starts where it was started reads nothing of the checkout by chance."""
    start = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='vtr-unit-') as cwd:
        p = subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-q', '-s',
                            directory, '-p', name], env=dict(env, VTR_OPENED_BY=name),
                           text=True, cwd=cwd, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, errors='replace')
    ran = RAN.findall(p.stdout)
    return p.returncode, int(ran[-1]) if ran else 0, time.monotonic() - start, p.stdout


def run_all(directory, names, env, at_once, times):
    """{name: run_file's result}; the output of a file that fails is printed at once."""
    results = {}
    with concurrent.futures.ThreadPoolExecutor(at_once) as pool:
        longest = sorted(names, key=lambda n: (-times.get(n, float('inf')), n))
        started = {pool.submit(run_file, directory, n, env): n for n in longest}
        for done in concurrent.futures.as_completed(started):
            name = started[done]
            results[name] = status, ran, seconds, out = done.result()
            if status or not ran:
                print('==> %s: %s after %.1f s\n%s\n==> end of %s' % (
                    name, 'failed' if ran else 'ran no test', seconds, out.strip(), name),
                      flush=True)
    return results


def reads(log):
    """{test file: {'reads': set, 'dirs': set, 'whole': [why]}} of the log
    sitecustomize.py wrote."""
    found = {}
    with open(log) as f:
        for line in f:
            name, kind, what = (line.rstrip('\n').split('\t', 2) + ['', ''])[:3]
            entry = found.setdefault(name, {'reads': set(), 'dirs': set(), 'whole': []})
            if kind == 'open':
                entry['reads'].add(what)
            elif kind == 'dir':
                entry['dirs'].add(what)
            elif kind == 'whole':
                entry['whole'].append(what)
    return found


def unlisted(found, listed):
    """{test file: a document it opened} of those not in `listed`."""
    return {name: min(d for d in entry['reads'] if d.endswith('.md'))
            for name, entry in found.items()
            if name not in listed and any(d.endswith('.md') for d in entry['reads'])}


def reached(entry, changed):
    """Why a change of the files CHANGED reaches a test file whose record is ENTRY, or
    None."""
    if entry is None:
        return 'no record'
    if not entry.get('passed'):
        return 'failed last'
    if entry.get('whole'):
        return 'starts ' + entry['whole']
    reads, dirs = set(entry.get('reads', ())), entry.get('dirs', ())
    for f in sorted(changed):
        if f in reads:
            return 'reads ' + f
        for d in dirs:
            if d == '.' or f.startswith(d.rstrip('/') + '/'):
                return 'lists %s, which holds %s' % (d, f)
    return None


def select(names, record, changed, env):
    """(the names to run, a note on why the rest do not run, or None when all run)."""
    if env.get('CI') or env.get('GITHUB_ACTIONS'):
        return names, None
    if changed is None:
        return names, None
    if any(f.startswith(SELECTOR) for f in changed):
        return names, None
    chosen = [n for n in names if reached(record.get(n), changed)]
    return chosen, '%d of %d tool test files, which read no file changed since %s (%d ' \
        'changed); --full runs them' % (len(names) - len(chosen), len(names), deps_reach.MAIN,
                                       len(changed))


def uses(text, path):
    """Whether the test file `text` imports the file `path`, starts it or reads it, as far as
    its name says: `check` is every tool's module of that name, `run.py` each of the three."""
    base = os.path.basename(path)
    stem, ext = os.path.splitext(base)
    if ext != '.py':
        return base in text
    return re.search(r'''\bimport\b[^\n]*\b%s\b|\bfrom (\w+\.)*%s\b|\b%s\.py\b|['"]%s['"]'''
                     .replace('%s', re.escape(stem)), text) is not None


def tests_of(directory, names, files):
    """Those of the test files `names` that are among `files` or use one of them."""
    changed = {os.path.basename(f) for f in files if f.startswith('tools/tests/')}
    found = []
    for name in names:
        with open(os.path.join(directory, name)) as f:
            text = f.read()
        if name in changed or any(uses(text, f) for f in files):
            found.append(name)
    return found


def main(argv, root=deps_reach.ROOT, listed=deps_reach.DOCUMENT_TESTS, at_once=None,
         env=os.environ):
    directory = os.path.join(root, 'tools', 'tests')
    names = sorted(os.path.basename(p) for p in glob.glob(os.path.join(directory, 'test_*.py')))
    gone = sorted(set(listed) - set(names))
    if gone:
        print('[FAIL] unit_tests: DOCUMENT_TESTS (tools/ci/deps_reach.py) names no test file: '
              + ', '.join(gone))
        return 1
    kept = os.path.join(root, 'build', 'ci-logs', 'unit-tests.json')
    known = os.path.join(root, 'build', 'ci-logs', 'unit-tests-reads.json')
    record = read_record(known)
    if argv == ['--documents']:
        names = sorted(listed)
    elif argv == ['--affected']:
        names, why = select(names, record, deps_reach.changed(root), env)
        if why:
            print('[skip] deps: ' + why)
        if not names:
            print('Ran no test file: none is reached by the change')
            return 0
    elif argv[:1] == ['--of'] and argv[1:]:
        names = tests_of(directory, names, argv[1:])
        if not names:
            print('no tool test imports or names a changed file')
            return 0
    elif argv:
        print(__doc__)
        return 2
    times, at_once, start = read_times(kept), at_once or jobs(), time.monotonic()
    fd, log = tempfile.mkstemp(prefix='vtr-opened-')
    os.close(fd)
    try:
        run_env = dict(env, VTR_OPENED_LOG=log, VTR_OPENED_ROOT=root,
                       PYTHONPATH=os.pathsep.join(
                           [OPENED] + [p for p in [env.get('PYTHONPATH')] if p]))
        results = run_all(directory, names, run_env, at_once, times)
        found = reads(log)
    finally:
        os.unlink(log)
    write_times(kept, {**times, **{n: round(r[2], 2) for n, r in results.items()}})
    for name, (status, ran, _, _) in results.items():
        entry = found.get(name, {'reads': set(), 'dirs': set(), 'whole': []})
        record[name] = {'passed': not status and bool(ran), 'reads': sorted(entry['reads']),
                        'dirs': sorted(entry['dirs']), 'whole': entry['whole'][0]
                        if entry['whole'] else None}
    write_json(known, {n: v for n, v in record.items() if n in names or
                       os.path.exists(os.path.join(directory, n))})
    extra = unlisted({n: e for n, e in found.items() if n in results}, listed)
    for name, document in sorted(extra.items()):
        print('[FAIL] %s opens %s: name it in DOCUMENT_TESTS (tools/ci/deps_reach.py), or a '
              'change of documents alone would leave it out' % (name, document))
    bad = sorted(n for n, (status, ran, _, _) in results.items() if status or not ran)
    if bad:
        print('[FAIL] unit_tests: ' + ', '.join(bad))
    print('Ran %d tests of %d files in %.1f s, %d at a time' % (
        sum(r[1] for r in results.values()), len(results), time.monotonic() - start, at_once))
    return 0 if results and not bad and not extra else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
