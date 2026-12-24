#!/usr/bin/env python3
"""Three tiers of testing, each under its time limit (the owner, 2026-12-12; CLAUDE.md):

  inner COMPONENT   under 5 minutes, while developing: one module's files formatted, its
                    test targets built on linux-gcc, all its tests run
  outer             under 20 minutes, before a feature is called done: format, deps,
                    compliance, tidy, and linux-gcc, linux-clang, TSan (the threaded
                    tests), FMA (the numeric tests) and the kvm-x86_64 images
  last-line         under 60 minutes, before a milestone is declared: the outer stages
                    and ASan, fuzzing, every other preset (QEMU and cross targets),
                    standalone libraries, release and package checks

A full sweep of every preset took hours, almost all of it rerunning tests whose inputs
had not changed. So outer and last-line keep a ledger per stage (build/ci-state/) of the
units that passed and the fingerprint of what each executed:

  test (per preset)   the command, its ctest properties, and the size and mtime of every
                      file and directory in the command line (binaries, images, scripts,
                      corpora), of the Python under tools/, and of every file in the
                      directory whose CMakeLists.txt defined the test (data read at run
                      time by a compiled-in path)
  format              the file and .clang-format
  tidy                the source, every header ninja recorded for its object, .clang-tidy
  standalone          every file of the library and of its dependencies (the manifest),
                      and cmake/
  fuzz                the fuzz binary and its corpus
  release, packages,  the tree: HEAD and the uncommitted diff
  boot-netns

A run builds what changed (ninja is incremental; ccache is shared by every checkout),
then runs only the units whose fingerprint differs from their last pass. At the deadline
it stops starting work, lets ctest stop (--stop-time), and reports what is left; the next
run picks it up from the ledger. A failed or unfinished unit is never recorded, so it
runs again. A skipped test is recorded as skipped (and listed), not as passed.

usage: run.py inner COMPONENT[,...] [--budget S]       (300 s)
       run.py outer|last-line [--budget S] [--only STAGE,...]   (1200 s, 3600 s)
       run.py status [outer|last-line] [--only STAGE,...]    what is left at this tree
       run.py ctest PRESET     the preset's tests by its selection (PRESETS), all of them
                               and not only what changed: `ci.sh build-test`'s test run.
                               Fails when the selection matches no test. A test whose
                               program is older than its build (a build that failed) does
                               not run, is listed as [INCOMPLETE], and fails the run. When every
                               failure is a QEMU test's timeout, each runs again alone:
                               one that passes is reported as "load timeout (passed alone
                               in N s)" and does not fail the run; one that fails alone
                               does.
       run.py --help           this text (an unknown option or stage starts nothing)
Exit: 0 everything in the tier has passed at this tree; 1 a unit failed; 2 a usage
error; 3 work is left (the deadline came first; run again).
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import signal
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from ci import scope, stale  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STATE = os.path.join(ROOT, 'build', 'ci-state')
LOGS = os.path.join(ROOT, 'build', 'ci-logs')
# A stage is not started with less time than this left: it would only be killed.
MIN_START = 15
JOBS = os.cpu_count() or 8

NUMERIC = ('^(fmath|linalg|color|wide|stability|timebase|robust|estimation|servo|clocksim'
           '|gpsdo)_test$')
TSAN = '^(allocator_family|sync_rings|core_cache|executor|uring|topology_linux)_test(_[0-9]+)?$'
# (preset, ctest selection). The order is the priority: what catches the most per second
# first. Tests labelled "long" (the simulated week) run optimized only (linux-clang).
# Tests labelled "quiet" measure accuracy in real time against a reference (the chrony
# comparison): on a loaded host they measure the load, so they run in a quiet-machine
# session (`ctest -L '^quiet$'` with nothing else running), never in a tier.
# qemu-user (linux-aarch64) has no io_uring (tests driving an io_uring program are
# labelled uring) and the namespace tests re-exec host tools.
# A label regex matches whole labels (^...$): every test also carries build-target:<target>
# (cmake/vtr.cmake), and a target's name may contain a label's word (core_example).
# Tests labelled "interop-runner" (the QUIC interop runner's cases, decision 0221: Docker,
# one at a time) run in the last line's interop-runner stage alone, on linux-gcc.
PRESETS = [
    ('linux-gcc', ['-LE', '^(long|quiet|interop-runner)$']),
    ('linux-asan', ['-LE', '^(long|quiet|interop-runner)$']),
    ('linux-clang', ['-LE', '^(quiet|interop-runner)$']),
    # The tests that start threads (std::thread in their sources). Until 2026-12-12 this
    # was `-L tsan`, a label no test carried: the stage built for fifteen minutes and
    # ran nothing.
    ('linux-tsan', ['-R', TSAN]),
    ('linux-fma', ['-R', NUMERIC]),
    ('kvm-x86_64', ['-LE', '^long$']),
    ('kvm-x86_64-1core', ['-LE', '^long$']),
    ('qemu-aarch64', ['-LE', '^long$']),
    ('qemu-aarch64-kernel', ['-LE', '^long$']),
    ('qemu-cortex-m', ['-LE', '^long$']),
    ('qemu-riscv32', ['-LE', '^long$']),
    ('linux-aarch64', ['-LE', '^(long|netns|example|uring|quiet)$']),
]
# A preset PRESETS does not list (linux-fuzz, linux-coverage) runs all but these.
DEFAULT_SELECT = ['-LE', '^(long|quiet|interop-runner)$']
INTEROP_RUNNER = ['-L', '^interop-runner$']


def selection(preset):
    """The ctest arguments choosing a preset's tests: the one definition the tiers and
    `ci.sh build-test` (through `run.py ctest`) share."""
    return scope.selection(dict(PRESETS).get(preset, DEFAULT_SELECT))


# --------------------------------------------------------------------------- utilities

class Deadline:
    def __init__(self, seconds):
        self.end = time.monotonic() + seconds

    def left(self):
        return self.end - time.monotonic()


def sha(*parts):
    h = hashlib.sha256()
    for p in parts:
        h.update(repr(p).encode())
        h.update(b'\0')
    return h.hexdigest()[:24]


_stat_cache = {}


def stat_of(path):
    """(mtime_ns, size) of a file; of a directory, a digest of every file under it."""
    if path in _stat_cache:
        return _stat_cache[path]
    try:
        if os.path.isdir(path):
            # A build tree or the checkout named as an argument (check_deps reads
            # build/linux-gcc) is not an input to digest: its files change every build.
            build = os.path.join(ROOT, 'build')
            if path.rstrip('/') in (ROOT, build) or path.startswith(build + '/') or \
                    not path.startswith(ROOT + '/'):
                _stat_cache[path] = None
                return None
            rows = []
            for d, dirs, files in os.walk(path):
                dirs[:] = sorted(x for x in dirs if not x.startswith('.'))
                for f in sorted(files):
                    st = os.stat(os.path.join(d, f))
                    rows.append((os.path.relpath(os.path.join(d, f), path), st.st_mtime_ns,
                                 st.st_size))
            v = sha(rows)
        else:
            st = os.stat(path)
            v = (st.st_mtime_ns, st.st_size)
    except OSError:
        v = None
    _stat_cache[path] = v
    return v


def tracked_files_under(d):
    """Files git tracks under d (absolute), plus untracked ones not ignored."""
    out = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '--', d], cwd=ROOT,
                         capture_output=True, text=True).stdout.split()
    return [os.path.join(ROOT, f) for f in out]


_dir_fp_cache = {}


def dir_fingerprint(d):
    if d not in _dir_fp_cache:
        _dir_fp_cache[d] = sha([(f, stat_of(f)) for f in tracked_files_under(d)])
    return _dir_fp_cache[d]


def tree_fingerprint():
    head = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, capture_output=True,
                          text=True).stdout
    diff = subprocess.run(['git', 'diff', 'HEAD'], cwd=ROOT, capture_output=True).stdout
    untracked = subprocess.run(['git', 'ls-files', '-o', '--exclude-standard'], cwd=ROOT,
                               capture_output=True, text=True).stdout.split()
    return sha(head, hashlib.sha256(diff).hexdigest(),
               [(f, stat_of(os.path.join(ROOT, f))) for f in untracked])


class Ledger:
    def __init__(self, name):
        self.path = os.path.join(scope.state_dir(STATE), name + '.json')
        try:
            self.data = json.load(open(self.path))
        except (OSError, ValueError):
            self.data = {}

    def done(self, key, fp):
        """Passed (or, for tests, skipped) with this fingerprint."""
        v = self.data.get(key)
        return v is not None and v['fp'] == fp

    def record(self, key, fp, outcome='passed'):
        self.data[key] = {'fp': fp, 'outcome': outcome}

    def save(self):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        tmp = self.path + '.tmp'
        with open(tmp, 'w') as f:
            json.dump(self.data, f, indent=0, sort_keys=True)
        os.replace(tmp, self.path)


def run_cmd(cmd, log, timeout, cwd=ROOT, env=None):
    """Runs cmd, appending its output to log. Returns (status, timed_out). The whole
    process group is stopped at the timeout."""
    if timeout <= 0:
        return None, True
    with open(log, 'a') as out:
        out.write('$ %s\n' % ' '.join(cmd))
        out.flush()
        p = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=out, stderr=subprocess.STDOUT,
                             start_new_session=True)
        try:
            return p.wait(timeout=timeout), False
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, signal.SIGTERM)
            try:
                p.wait(timeout=10)
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
                p.wait()
            out.write('\n[ci: stopped at the deadline]\n')
            return None, True


def excerpt(log, n=15):
    try:
        lines = open(log, errors='replace').read().splitlines()
    except OSError:
        return []
    pat = re.compile(r'error:|undefined (reference|symbol)|check failed|^FAILED|\*\*\*Failed|'
                     r'Failed|ERROR:|panic|Timeout|warning:|FAIL')
    seen, rows = set(), []
    for l in lines:
        if pat.search(l) and l not in seen:
            seen.add(l)
            rows.append(l.replace(ROOT + '/', ''))
    return rows[:n] + ['--- tail ---'] + [l.replace(ROOT + '/', '') for l in lines[-6:]]


class Result:
    """ok: work done and passed; clean: nothing to do; FAIL; left: the deadline came first."""

    def __init__(self, state, note='', log=None, detail=()):
        self.state, self.note, self.log, self.detail = state, note, log, list(detail)


def fresh_log(name):
    return scope.fresh_log(LOGS, name)


def pool_run(units, work, dl, ledger, log):
    """Runs work(unit) -> (ok, output) for (key, fp, arg) units in parallel until the
    deadline; records passes. Returns (passed, failed keys, left count)."""
    passed, failed, left = 0, [], 0
    with concurrent.futures.ThreadPoolExecutor(JOBS) as ex:
        futures = {}
        it = iter(units)
        def submit_next():
            for key, fp, arg in it:
                if dl.left() < 5:
                    return False
                futures[ex.submit(work, arg, dl)] = (key, fp)
                return True
            return False
        for _ in range(JOBS * 2):
            if not submit_next():
                break
        while futures:
            done, _ = concurrent.futures.wait(futures,
                                              return_when=concurrent.futures.FIRST_COMPLETED)
            for f in done:
                key, fp = futures.pop(f)
                ok, output = f.result()
                if ok is None:
                    left += 1
                elif ok:
                    passed += 1
                    ledger.record(key, fp)
                else:
                    failed.append(key)
                    with open(log, 'a') as out:
                        out.write('== %s\n%s\n' % (key, output))
                submit_next()
        left += sum(1 for _ in it)
    ledger.save()
    return passed, failed, left


def run_capture(cmd, dl, cwd=ROOT):
    """For pool work: (ok, output); ok None when the deadline stopped it."""
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=max(1, dl.left()))
    except subprocess.TimeoutExpired:
        return None, ''
    return p.returncode == 0, p.stdout + p.stderr


def sources():
    out = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=ROOT, capture_output=True,
                         text=True).stdout.split()
    return [f for f in out if re.match(r'(libraries|hal|platforms|tools|examples|tests)/', f)]


# --------------------------------------------------------------------------- stages

def stage_format(dl, dry):
    ledger = Ledger('format')
    cfg = stat_of(os.path.join(ROOT, '.clang-format'))
    files = sources()
    if not files:
        # git ls-files failing (no checkout, no git) lists nothing, which is not clean.
        return 'no sources listed' if dry else Result('FAIL', 'no sources listed by git ls-files')
    units = [(f, sha(stat_of(os.path.join(ROOT, f)), cfg), f) for f in files]
    units = [u for u in units if not ledger.done(u[0], u[1])]
    if dry or not units:
        return len(units)
    log = fresh_log('format')
    def work(f, dl):
        return run_capture(['clang-format-20', '--dry-run', '--Werror', f], dl)
    return pool_run(units, work, dl, ledger, log), log


def configured(preset):
    return os.path.exists(os.path.join(ROOT, 'build', preset, 'build.ninja'))


def stage_build(preset, dl, dry, log=None):
    """Configure if needed, then build. Returns None when built, else a Result."""
    bdir = os.path.join(ROOT, 'build', preset)
    if dry:
        if not configured(preset):
            return 'not configured'
        p = subprocess.run(['ninja', '-C', bdir, '-n'], capture_output=True, text=True)
        return None if 'no work to do' in p.stdout else 'build out of date'
    log = log or fresh_log(preset)
    if not configured(preset):
        rc, late = run_cmd(['cmake', '--preset', preset], log, dl.left())
        if late:
            return Result('left', 'configure', log)
        if rc:
            return Result('FAIL', 'configure', log, excerpt(log))
    rc, late = run_cmd(['cmake', '--build', '--preset', preset], log, dl.left())
    if rc and not late and \
            "rebuilding 'build.ninja': subcommand failed" in open(log, errors='replace').read():
        # ninja's regeneration keeps the old cache, so a cache variable a preset gained
        # since this tree was configured never reaches it (kvm-x86_64 and
        # VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS, 2026-12-13): configure from the preset.
        rc, late = run_cmd(['cmake', '--preset', preset], log, dl.left())
        if not rc and not late:
            rc, late = run_cmd(['cmake', '--build', '--preset', preset], log, dl.left())
    if late:
        return Result('left', 'build unfinished', log)
    if rc:
        return Result('FAIL', 'build', log, excerpt(log))
    return None


_py_fp = None


def tools_python_fp():
    global _py_fp
    if _py_fp is None:
        # Test helpers exclude the CI runner itself.
        rows = []
        for d, dirs, files in os.walk(os.path.join(ROOT, 'tools')):
            if d == os.path.join(ROOT, 'tools'):
                dirs[:] = [x for x in dirs if x != 'ci']
            for f in sorted(files):
                if f.endswith('.py'):
                    rows.append((os.path.join(d, f), stat_of(os.path.join(d, f))))
        _py_fp = sha(sorted(rows))
    return _py_fp


def test_units(preset, select):
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from ci.tidy_contracts import dependency_fingerprint  # noqa: E402
    bdir = os.path.join(ROOT, 'build', preset)
    p = subprocess.run(['ctest', '--show-only=json-v1'] + select, cwd=bdir, capture_output=True,
                       text=True)
    if p.returncode:
        return None
    j = json.loads(p.stdout)
    graph = j.get('backtraceGraph', {})
    nodes, files = graph.get('nodes', []), graph.get('files', [])
    units = []
    for t in j['tests']:
        # The directory whose CMakeLists.txt defined the test: the first file up the
        # backtrace that is not one of cmake/'s helpers.
        definer = None
        n = t.get('backtrace')
        while n is not None and n < len(nodes):
            f = files[nodes[n]['file']]
            if not f.startswith(os.path.join(ROOT, 'cmake') + '/'):
                definer = os.path.dirname(f)
                break
            n = nodes[n].get('parent')
        paths = [a for a in t.get('command', []) if a.startswith('/') and not a.startswith('/usr/')
                 and not a.startswith('/proc')]
        fp = sha(dependency_fingerprint(t, bdir, definer, dir_fingerprint, stat_of),
                 t.get('command'), t.get('properties'), [(a, stat_of(a)) for a in paths],
                 tools_python_fp(), scope.CURRENT,
                 dir_fingerprint(definer) if definer and definer != ROOT else None)
        units.append((t['name'], fp))
    return units


no_tests_note = scope.no_tests_note


def run_ctest(preset):
    """`run.py ctest PRESET`: every test the preset's selection names, in one ctest run.
    The exit status is ctest's, or 1 when the selection matches no test."""
    select = selection(preset)
    bdir = os.path.join(ROOT, 'build', preset)
    p = subprocess.run(['ctest', '--show-only=json-v1'] + select, cwd=bdir, capture_output=True,
                       text=True)
    if p.returncode:
        sys.stderr.write(p.stderr)
        print('run.py ctest: ctest could not list the tests of %s' % preset)
        return 1
    tests = json.loads(p.stdout)['tests']
    if not tests:
        print('run.py ctest: %s: %s' % (preset, no_tests_note(select)))
        return 1
    scope.evidence(STATE, preset, (t['name'] for t in tests))
    print('run.py ctest: %s: %d tests (%s)' % (preset, len(tests), ' '.join(select)))
    old = stale.stale_tests(tests, bdir)
    for test, why in sorted(old.items()):
        print('run.py ctest: [INCOMPLETE] %s: not run, its program is older than its build: %s'
              % (test, why))
    sys.stdout.flush()
    if len(old) == len(tests):
        print('run.py ctest: %s: no test ran: build the preset first' % preset)
        return 1
    if old:
        lst = os.path.join(scope.state_dir(STATE), preset + '.current')
        os.makedirs(os.path.dirname(lst), exist_ok=True)
        with open(lst, 'w') as f:
            f.writelines(t['name'] + '\n' for t in tests if t['name'] not in old)
        select = select + ['--tests-from-file', lst]
    rc = run_selected(preset, tests, select)
    if old:
        print('run.py ctest: %s: [INCOMPLETE] %d of %d tests not run (listed above): their '
              'build failed or is out of date' % (preset, len(old), len(tests)))
    return rc or (1 if old else 0)


def run_selected(preset, tests, select):
    """The exit status of one ctest run of `select`, whose `tests` ctest listed."""
    rc, out = ctest_streamed(['ctest', '--preset', preset, '--no-tests=error'] + select)
    if rc == 0:
        return 0
    failed = failed_tests(out)
    labels = {t['name']: next((pr['value'] for pr in t.get('properties', ())
                               if pr['name'] == 'LABELS'), []) for t in tests}
    qemu_timeouts = [n for n, why in failed if why == 'Timeout' and 'qemu' in labels.get(n, ())]
    if not failed or len(qemu_timeouts) < len(failed):
        return rc  # a failure that is not a QEMU test's timeout stands as it is
    # Every failure is a QEMU guest that ran out of time beside the other tests: run each
    # again alone. One that passes alone timed out under load; one that fails alone failed.
    still = []
    for name in qemu_timeouts:
        start = time.monotonic()
        alone = subprocess.run(['ctest', '--preset', preset, '-R', '^%s$' % re.escape(name),
                                '--output-on-failure'], cwd=ROOT, capture_output=True, text=True)
        secs = time.monotonic() - start
        if alone.returncode == 0:
            print('run.py ctest: load timeout (passed alone in %.0f s): %s' % (secs, name))
        else:
            print('run.py ctest: %s timed out, and fails alone too (%.0f s):' % (name, secs))
            print(alone.stdout[-3000:])
            still.append(name)
    sys.stdout.flush()
    return 1 if still else 0


def ctest_streamed(cmd):
    """(status, output) of `cmd` run in ROOT, its output printed as it comes (the stage's
    log, or the terminal with VTR_CI_VERBOSE) and kept."""
    lines = []
    with subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors='replace') as proc:
        for line in proc.stdout:
            sys.stdout.write(line)
            lines.append(line)
    sys.stdout.flush()
    return proc.returncode, ''.join(lines)


FAILED_LINE = re.compile(r'^\s*\d+ - (\S+) \(([^)]+)\)', re.M)


def failed_tests(out):
    """[(name, why)] of ctest's "The following tests FAILED:" list (why: Failed, Timeout,
    SEGFAULT, Not Run, ...)."""
    tail = out.rsplit('The following tests FAILED:', 1)
    return FAILED_LINE.findall(tail[1]) if len(tail) == 2 else []


def stage_preset(preset, select, dl, dry):
    ledger = Ledger('test-' + preset)
    if dry:
        b = stage_build(preset, dl, True)
        if b:
            return b
        units = test_units(preset, select)
        if units is None:
            return 'ctest failed to list'
        if not units:
            return no_tests_note(select)
        pending = [n for n, fp in units if not ledger.done(n, fp)]
        return len(pending)
    log = fresh_log(preset)
    b = stage_build(preset, dl, False, log)
    if b:
        return b
    units = test_units(preset, select)
    if units is None:
        return Result('FAIL', 'ctest -N', log, excerpt(log))
    if not units:
        return Result('FAIL', no_tests_note(select), log)
    fps = dict(units)
    scope.evidence(STATE, preset, fps)
    pending = [n for n, fp in units if not ledger.done(n, fp)]
    skipped_before = sorted(n for n, fp in units if ledger.done(n, fp) and
                            ledger.data[n]['outcome'] == 'skipped')
    if not pending:
        return Result('clean', '%d tests unchanged%s' % (len(units), skipped_note(skipped_before)))
    if dl.left() < MIN_START:
        return Result('left', '%d tests not started' % len(pending))
    directory = scope.state_dir(STATE)
    os.makedirs(directory, exist_ok=True)
    lst = os.path.join(directory, preset + '.tests')
    with open(lst, 'w') as f:
        f.write('\n'.join(pending) + '\n')
    junit = os.path.join(directory, preset + '.junit.xml')
    if os.path.exists(junit):
        os.remove(junit)
    stop = time.strftime('%H:%M:%S', time.localtime(time.time() + dl.left() - 5))
    run_cmd(['ctest', '--preset', preset, '--tests-from-file', lst, '--stop-time', stop,
             '--output-junit', junit], log, dl.left() + 30)
    passed, failed, skipped, left = 0, [], [], []
    seen = set()
    try:
        cases = ET.parse(junit).getroot().iter('testcase')
    except (OSError, ET.ParseError):
        cases = []
    for c in cases:
        name = c.get('name')
        seen.add(name)
        status = c.get('status')
        if status == 'run' and c.find('failure') is None:
            passed += 1
            ledger.record(name, fps[name])
        elif status in ('notrun', 'disabled') or c.find('skipped') is not None:
            skipped.append(name)
            ledger.record(name, fps[name], 'skipped')
        else:
            fail = c.find('failure')
            msg = (fail.get('message') if fail is not None else '') or ''
            # A test ctest stopped at --stop-time did not fail; it is left for the next run.
            if 'Timeout' in msg and dl.left() < 10:
                left.append(name)
            else:
                failed.append(name)
    left += [n for n in pending if n not in seen]
    ledger.save()
    note = '%d of %d tests run, %d passed' % (len(seen), len(units), passed)
    if skipped:
        note += ', %d skipped (%s)' % (len(skipped), ', '.join(skipped[:5]))
    if failed:
        return Result('FAIL', note + '; failed: ' + ', '.join(failed[:10]), log, excerpt(log))
    if left:
        return Result('left', note + '; %d left' % len(left), log)
    return Result('ok', note, log)


def skipped_note(names):
    return '; skipped: %s' % ', '.join(names[:5]) if names else ''


def tidy_units(bdir, files, args=()):
    """(file, fingerprint) for each source, from ninja's recorded header dependencies."""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from ci.tidy_cache import compile_variants, variant_headers  # noqa: E402
    with open(os.path.join(bdir, 'compile_commands.json')) as stream:
        db = json.load(stream)
    command_of = compile_variants(db)
    p = subprocess.run(['ninja', '-C', bdir, '-t', 'deps'], capture_output=True, text=True)
    deps, cur = {}, None
    for line in p.stdout.splitlines():
        if line and not line.startswith(' '):
            cur = line.split(':', 1)[0]
            deps[cur] = []
        elif line.strip() and cur:
            deps[cur].append(line.strip())
    cfg = stat_of(os.path.join(ROOT, '.clang-tidy'))
    units = []
    for rel in files:
        f = os.path.join(ROOT, rel)
        command = command_of.get(os.path.realpath(f))
        if command is None:
            raise ValueError('no compile command for %s in %s' % (rel, bdir))
        hdrs = variant_headers(command, deps, bdir)
        if hdrs is None:
            # Missing header dependencies cannot establish a stable analysis result.
            units.append((rel, sha(rel, time.time())))
            continue
        units.append((rel, sha(cfg, command, args, stat_of(f),
                              [(h, stat_of(os.path.join(bdir, h))) for h in hdrs])))
    return units


def cross_tidy_args(preset):
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import check  # noqa: E402
    return check.gcc_cross_tidy_args(preset)


def stage_tidy(dl, dry):
    """Analyze each source with the same supported profile as component lint."""
    srcs = [f for f in sources() if f.endswith('.cpp') and re.match(r'(libraries|hal)/', f)]
    if not srcs:
        return 'no sources listed' if dry else Result('FAIL', 'no sources listed by git ls-files')
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import check  # noqa: E402
    from ci.tidy_contracts import ast_sources  # noqa: E402
    groups = {}
    profiles = check.TIDY_CROSS | check.TIDY_MACHINE
    for f in srcs:
        preset = next((p for pre, p in profiles.items() if f.startswith(pre)),
                      'linux-clang')
        groups.setdefault(preset, []).append(f)
    ledger = Ledger('tidy')
    units, missing, contracts, absent = [], [], 0, ''
    for preset, files in groups.items():
        if check.absent_here(preset):
            absent += '; %d %s sources unchecked (no headers here)' % (len(files), preset)
            continue
        bdir = os.path.join(ROOT, 'build', preset)
        if not os.path.exists(os.path.join(bdir, 'compile_commands.json')):
            missing.append(preset)
            continue
        if not dry:
            log = fresh_log('tidy-configure-' + preset)
            rc, late = run_cmd(['cmake', '--build', '--preset', preset,
                                '--target', 'build.ninja'], log, dl.left())
            if late or rc:
                return Result('left' if late else 'FAIL', 'tidy metadata', log, excerpt(log))
        args = cross_tidy_args(preset)
        try:
            if preset == 'linux-clang':
                files, contracts = ast_sources(bdir, files, test_units, Ledger('test-linux-clang'))
            selected = tidy_units(bdir, files, args)
        except ValueError as error:
            return str(error) if dry else Result('FAIL', str(error))
        for rel, fp in selected:
            key = preset + ':' + rel
            if not ledger.done(key, fp):
                units.append((key, fp, (bdir, rel, args)))
    if dry:
        if missing:
            return '%d files; not built: %s' % (len(units), ', '.join(missing))
        return len(units)
    if missing:
        return Result('FAIL', 'tidy profiles not configured: ' + ', '.join(missing))
    if not units:
        return Result('clean', 'unchanged; %d compiler contract tests current' % contracts + absent)
    log = fresh_log('tidy')
    def work(arg, dl):
        bdir, rel, args = arg
        return run_capture(['clang-tidy-20', '-p', bdir, '--quiet', rel] + args, dl)
    result = as_result((pool_run(units, work, dl, ledger, log), log))
    result.note += '; %d compiler contract tests current' % contracts
    result.note += absent
    return result


def stage_standalone(dl, dry):
    """Every library configured on its own and its own sources compiled with only its
    declared dependencies. Its tests run in the presets, not again here (that rerun was
    most of a 3.7-hour stage)."""
    manifest = os.path.join(ROOT, 'build', 'linux-gcc', 'vtr-manifest.json')
    comps = {c['name']: c for c in json.load(open(manifest))}
    cmake_fp = dir_fingerprint(os.path.join(ROOT, 'cmake'))
    def closure(name, seen):
        for d in comps.get(name, {}).get('deps', []):
            if d not in seen:
                seen.add(d)
                closure(d, seen)
        return seen
    ledger = Ledger('standalone')
    units = []
    for name, c in sorted(comps.items()):
        d = c['dir']
        if not os.path.exists(os.path.join(d, 'CMakeLists.txt')) or not re.match(
                re.escape(ROOT) + r'/(libraries|hal)/', d):
            continue
        # The tag: a pass recorded before the stage compiled anything (it looked for the
        # target under the component's name) is not a pass.
        fp = sha(STANDALONE_VERSION, cmake_fp, dir_fingerprint(d),
                 [dir_fingerprint(comps[x]['dir']) for x in sorted(closure(name, set()))
                  if x in comps])
        if not ledger.done(name, fp):
            units.append((name, fp, (name, d)))
    if dry:
        return len(units)
    if not units:
        return Result('clean', 'unchanged')
    log = fresh_log('standalone')
    launcher = 'ccache;base_dir=%s;hash_dir=false;max_size=60G' % ROOT
    def work(arg, dl):
        name, d = arg
        b = os.path.join(ROOT, 'build', 'standalone', name)
        cache = os.path.join(b, 'CMakeCache.txt')
        home = 'CMAKE_HOME_DIRECTORY:INTERNAL=%s\n' % os.path.realpath(d)
        if os.path.exists(cache) and home not in open(cache).read():
            os.remove(cache)
        ok, out = run_capture(['cmake', '-S', d, '-B', b, '-G', 'Ninja',
                               '-DCMAKE_CXX_COMPILER=/usr/bin/g++-14', '-DVTR_WERROR=ON',
                               '-DCMAKE_CXX_COMPILER_LAUNCHER=' + launcher], dl)
        if not ok:
            return ok, out
        p = subprocess.run(['ninja', '-C', b, '-t', 'targets', 'all'], capture_output=True,
                           text=True)
        if p.returncode:
            return False, out + p.stdout + p.stderr + '\nninja -t targets failed in ' + b
        target, why = standalone_target(name, d, p.stdout)
        if why:
            return False, out + '\n' + why
        if target is None:
            return True, out  # header-only: the configure is the check
        return run_capture(['ninja', '-C', b, '-j', '2', target], dl)
    return pool_run(units, work, dl, ledger, log), log


STANDALONE_VERSION = 'standalone-2: builds vtr_<name>'
COMPILED = ('.cpp', '.cc', '.c', '.S', '.s')


def target_name(name):
    """vtr_target_name in cmake/vtr.cmake: vtr::core-cache is the target vtr_core_cache."""
    return 'vtr_' + name.replace('-', '_')


def standalone_target(name, d, targets):
    """What the standalone stage builds of the component NAME in directory D, given its
    configured tree's `ninja -t targets all`: (target, None), (None, None) when it is
    header-only in this configuration, or (None, why) when it compiles sources and has no
    target by its name. Compiled sources are known two ways, neither from the name: the
    tree compiles an object of the project's own src/, or src/ holds sources that the
    CMakeLists.txt never makes header-only (unwind is header-only on a host, compiled in
    an image)."""
    target = target_name(name)
    if re.search(r'^%s: ' % re.escape(target), targets, re.M):
        return target, None
    objects = re.search(r'^CMakeFiles/[^/:]+\.dir/src/\S+\.o: ', targets, re.M)
    srcs = [f for f in tracked_files_under(os.path.join(d, 'src')) if f.endswith(COMPILED)]
    try:
        with open(os.path.join(d, 'CMakeLists.txt')) as f:
            header_only = 'HEADER_ONLY' in f.read()
    except OSError:
        header_only = False
    if objects or (srcs and not header_only):
        return None, ('%s has sources to compile (%s) and its configured tree has no target '
                      '%s' % (name, objects.group(0).rstrip(': ') if objects else
                              os.path.relpath(srcs[0], d), target))
    return None, None


def stage_fuzz(dl, dry):
    """Each fuzz target whose binary or corpus changed, 20 s from its committed corpus.
    Long campaigns: tools/fuzz/campaign.py."""
    bdir = os.path.join(ROOT, 'build', 'linux-fuzz')
    ledger = Ledger('fuzz')
    def units_now():
        out, found, unbuilt = [], 0, []
        for d, _, files in os.walk(bdir):
            for f in files:
                p = os.path.join(d, f)
                if f.endswith('_fuzz.corpus') and not os.path.isfile(p[:-len('.corpus')]):
                    # vtr_fuzz writes the sidecar at configure: the build owes its binary.
                    unbuilt.append(os.path.relpath(p[:-len('.corpus')], bdir))
                if f.endswith('_fuzz') and os.access(p, os.X_OK) and os.path.isfile(p):
                    found += 1
                    corpus = open(p + '.corpus').read().strip() \
                        if os.path.exists(p + '.corpus') else None
                    fp = sha(stat_of(p), stat_of(corpus) if corpus else None)
                    if not ledger.done(os.path.relpath(p, bdir), fp):
                        out.append((os.path.relpath(p, bdir), fp, (p, corpus)))
        return sorted(out), found, sorted(unbuilt)
    if dry:
        b = stage_build('linux-fuzz', dl, True)
        return b or len(units_now()[0])
    log = fresh_log('fuzz')
    b = stage_build('linux-fuzz', dl, False, log)
    if b:
        return b
    units, found, unbuilt = units_now()
    if not found:
        return Result('FAIL', 'no fuzz binary in ' + os.path.relpath(bdir, ROOT))
    if unbuilt:
        return Result('FAIL', '%d fuzz targets declared and not built: %s (a removed target '
                      'leaves its .corpus file: delete it)'
                      % (len(unbuilt), ', '.join(unbuilt[:5])))
    if not units:
        return Result('clean', 'unchanged')
    secs = int(os.environ.get('VTR_FUZZ_SECONDS', '20'))
    def work(arg, dl):
        p, corpus = arg
        if dl.left() < secs + 5:
            return None, ''
        if corpus and not os.path.isdir(corpus):
            # cp would fail unchecked and the target run from nothing.
            return False, 'the seed corpus %s is not a directory' % corpus
        work_dir = p + '.work'
        subprocess.run(['rm', '-rf', work_dir])
        os.makedirs(work_dir)
        if corpus:
            subprocess.run(['cp', '-r', corpus + '/.', work_dir + '/'])
        return run_capture([p, '-max_total_time=%d' % secs, '-max_len=8192', '-print_final_stats=0',
                            '-artifact_prefix=%s.' % p, work_dir], dl)
    return pool_run(units, work, dl, ledger, log), log


def tree_stage(name, fp_fn):
    """A stage of tools/ci.sh keyed on a fingerprint (the tree, or its inputs)."""
    def stage(dl, dry):
        ledger = Ledger('stages')
        fp = fp_fn()
        if ledger.done(name, fp):
            return 0 if dry else Result('clean', 'unchanged')
        if dry:
            return 1
        log = fresh_log(name)
        rc, late = run_cmd([os.path.join(ROOT, 'tools', 'ci.sh'), name], log, dl.left())
        if late:
            return Result('left', '', log)
        if rc:
            return Result('FAIL', '', log, excerpt(log))
        ledger.record(name, fp)
        ledger.save()
        return Result('ok', '', log)
    return stage


def always_stage(name):
    """A stage that takes seconds and reads the whole tree: deps, compliance."""
    def stage(dl, dry):
        if dry:
            return 'runs every time'
        log = fresh_log(name)
        rc, late = run_cmd([os.path.join(ROOT, 'tools', 'ci.sh'), name], log, dl.left())
        if late:
            return Result('left', '', log)
        return Result('FAIL', '', log, excerpt(log)) if rc else Result('ok', '', log)
    return stage


def regenerate(dl, dry):
    """deps and compliance read the linux-gcc configure: bring it up to date (a stale
    one lacked a merged branch's tests, 2026-12-12)."""
    if dry:
        return 'runs every time'
    log = fresh_log('regenerate')
    if not configured('linux-gcc'):
        rc, late = run_cmd(['cmake', '--preset', 'linux-gcc'], log, dl.left())
    else:
        rc, late = run_cmd(['ninja', '-C', os.path.join(ROOT, 'build', 'linux-gcc'), 'build.ninja'],
                           log, dl.left())
    if late:
        return Result('left', '', log)
    return Result('FAIL', '', log, excerpt(log)) if rc else Result('ok', '', log)


def boot_fp():
    return sha(stat_of(os.path.join(ROOT, 'build/kvm-x86_64/vtr/x86_64-uefi/boot_smoke.img')),
               stat_of(os.path.join(ROOT, 'tests/integration/netns_probe.py')))


def preset_stage(p):
    return lambda dl, dry: stage_preset(p, selection(p), dl, dry)


STAGES = dict([
    ('format', stage_format),
    ('regenerate', regenerate),
    ('deps', always_stage('deps')),
    ('compliance', always_stage('compliance')),
    ('tidy', stage_tidy),
    ('boot-netns', tree_stage('boot-netns', boot_fp)),
    ('release', tree_stage('release', tree_fingerprint)),
    ('packages', tree_stage('packages', tree_fingerprint)),
    ('standalone', stage_standalone),
    ('fuzz', stage_fuzz),
    ('interop-runner',
     lambda dl, dry: stage_preset('linux-gcc', scope.selection(INTEROP_RUNNER), dl, dry)),
] + [(p, preset_stage(p)) for p, _ in PRESETS])

# The tiers (the owner, 2026-12-12). Each runs its stages in order, in priority, until its
# deadline. The last line includes the outer loop's stages: what the outer loop passed
# at this tree is clean there and costs seconds.
OUTER = ['format', 'regenerate', 'deps', 'compliance', 'linux-gcc', 'linux-clang', 'tidy',
         'linux-tsan', 'linux-fma', 'kvm-x86_64']
LAST_LINE = OUTER + ['linux-asan', 'fuzz', 'boot-netns', 'kvm-x86_64-1core', 'qemu-aarch64',
                     'qemu-aarch64-kernel', 'qemu-cortex-m', 'qemu-riscv32', 'linux-aarch64',
                     'release', 'packages', 'standalone', 'interop-runner']
TIERS = {'outer': (OUTER, 1200), 'last-line': (LAST_LINE, 3600)}
assert set(LAST_LINE) == set(STAGES)


def inner(components, budget):
    """One module while it is being worked on: its files formatted, its test targets
    built on linux-gcc (only those), all its tests run. No ledger: while developing,
    the module's tests are what you want to see, every time."""
    dl = Deadline(budget)
    start = time.monotonic()
    preset, bdir = 'linux-gcc', os.path.join(ROOT, 'build', 'linux-gcc')
    log = fresh_log('inner')
    if not configured(preset):
        run_cmd(['cmake', '--preset', preset], log, dl.left())
    else:
        run_cmd(['ninja', '-C', bdir, 'build.ninja'], log, dl.left())
    comps = {c['name']: c['dir'] for c in json.load(open(os.path.join(bdir, 'vtr-manifest.json')))}
    dirs = []
    for c in components:
        d = comps.get(c) or (os.path.join(ROOT, c) if os.path.isdir(os.path.join(ROOT, c))
                             else None)
        if not d:
            sys.exit('ci inner: no component or directory %s (tools/check.py list %s)' % (c, c))
        dirs.append(d.rstrip('/') + '/')
    # Format: the module's files.
    files = [f for f in sources() if any((os.path.join(ROOT, f)).startswith(d) for d in dirs)]
    bad = [f for f in files if subprocess.run(['clang-format-20', '--dry-run', '--Werror', f],
                                              cwd=ROOT, capture_output=True).returncode]
    print('ci: [%s] format (%d files)%s' % ('FAIL' if bad else 'ok', len(files),
                                            ': ' + ', '.join(bad[:5]) if bad else ''))
    # The tests defined under the module's directories, and the build outputs they run.
    p = subprocess.run(['ctest', '--show-only=json-v1', '-LE', '^long$'], cwd=bdir,
                       capture_output=True, text=True)
    j = json.loads(p.stdout)
    nodes, gfiles = j['backtraceGraph']['nodes'], j['backtraceGraph']['files']
    names, targets, unbuilt = [], set(), set()
    for t in j['tests']:
        n, hit = t.get('backtrace'), False
        while n is not None:
            if any(gfiles[nodes[n]['file']].startswith(d) for d in dirs):
                hit = True
                break
            n = nodes[n].get('parent')
        if hit:
            names.append(t['name'])
            if 'command' not in t:
                # ctest leaves out the command of a test whose executable has not been
                # built yet (a new module): build every executable in its directory.
                wd = [p['value'] for p in t.get('properties', [])
                      if p['name'] == 'WORKING_DIRECTORY']
                if wd and wd[0].startswith(bdir + '/'):
                    unbuilt.add(os.path.relpath(wd[0], bdir) + '/')
            for a in t.get('command', []):
                if a.startswith(bdir + '/') and not os.path.isdir(a):
                    targets.add(os.path.relpath(a, bdir))
    if not names:
        sys.exit('ci inner: no tests defined under %s' % ', '.join(dirs))
    # Only what ninja builds (a test may also name a file the configure wrote).
    listing = subprocess.run(['ninja', '-C', bdir, '-t', 'targets', 'all'], capture_output=True,
                             text=True).stdout.splitlines()
    known = {l.rsplit(':', 1)[0] for l in listing}
    targets = {t for t in targets if t in known}
    for l in listing:
        out, _, rule = l.rpartition(': ')
        if '_EXECUTABLE_LINKER_' in rule and any(out.startswith(u) and '/' not in out[len(u):]
                                                 for u in unbuilt):
            targets.add(out)
    t0 = time.monotonic()
    rc, late = run_cmd(['ninja', '-C', bdir] + sorted(targets), log, dl.left())
    print('ci: [%s] build %d targets (%.0f s)' % ('left' if late else 'FAIL' if rc else 'ok',
                                                 len(targets), time.monotonic() - t0))
    failed = ['format'] if bad else []

    def last_line(left=''):
        """inner's verdict: the steps that failed, by name, or the one LEFT unfinished."""
        said = ['failed: ' + ', '.join(failed)] if failed else []
        said += ['unfinished: ' + left] if left else []
        print('ci: inner %s %s (%.0f s); log: %s' % (
            ','.join(components), '; '.join(said) or 'passed', time.monotonic() - start, log))

    if rc or late:
        print('\n'.join('    ' + l for l in excerpt(log)) + '\n    log: ' + log)
        failed += [] if late else ['build']
        last_line('build' if late else '')
        return 1
    lst = os.path.join(STATE, 'inner.tests')
    os.makedirs(STATE, exist_ok=True)
    with open(lst, 'w') as f:
        f.write('\n'.join(names) + '\n')
    stop = time.strftime('%H:%M:%S', time.localtime(time.time() + dl.left() - 5))
    t0 = time.monotonic()
    rc, late = run_cmd(['ctest', '--preset', preset, '--tests-from-file', lst, '--stop-time', stop],
                       log, dl.left() + 30)
    summary = [l for l in open(log, errors='replace').read().splitlines() if 'tests passed' in l]
    if rc and dl.left() < 10:
        # ctest stopped the rest at the deadline: the module's tests are too slow for the
        # inner loop. Which ones: ctest's list in the log (Timeout).
        print('ci: [left] test %d tests (%.0f s): the 5-minute limit came first%s; tests over a '
              'minute are defects to shrink\n    log: %s' % (
                  len(names), time.monotonic() - t0, ': ' + summary[-1].strip() if summary else '',
                  log))
        last_line('test')
        return 3
    print('ci: [%s] test %d tests (%.0f s)%s' % ('FAIL' if rc else 'ok', len(names),
                                                time.monotonic() - t0,
                                                ': ' + summary[-1].strip() if summary else ''))
    if rc:
        print('\n'.join('    ' + l for l in excerpt(log)) + '\n    log: ' + log)
        failed.append('test')
    last_line()
    return 1 if failed else 0


def as_result(r, log=None):
    """Pool stages return ((passed, failed, left), log); presets and others a Result."""
    if isinstance(r, Result):
        return r
    if isinstance(r, tuple) and len(r) == 2 and isinstance(r[0], tuple):
        (passed, failed, left), log = r
        note = '%d passed' % passed
        if failed:
            return Result('FAIL', note + '; failed: ' + ', '.join(failed[:10]), log, excerpt(log))
        if left:
            return Result('left', note + '; %d left' % left, log)
        return Result('ok', note, log)
    if r is None or r == 0:
        return Result('clean', 'unchanged')
    return Result('FAIL', str(r))


class Usage(argparse.ArgumentParser):
    """The command line's parser: --help prints this file's comment. A usage error exits 2
    with the usage lines, before any stage starts."""

    def format_help(self):
        return __doc__

    def format_usage(self):
        return __doc__[__doc__.index('usage: run.py'):__doc__.index('Exit: 0')]


def parse(argv):
    """(mode, name, budget, stages) of a command line without its --scope: `name` is the
    components, preset or tier the mode names; `budget` None when not given; `stages` the
    tier's stage names --only keeps, None for `inner` and `ctest`. Everything it does not
    know, in any position, is a usage error: an option once started the outer tier."""
    ap = Usage(prog='run.py', allow_abbrev=False)
    ap.add_argument('mode', nargs='?', default='outer',
                    choices=['inner', 'outer', 'last-line', 'status', 'ctest'])
    ap.add_argument('name', nargs='?')
    ap.add_argument('--budget', type=float)
    ap.add_argument('--only')
    a = ap.parse_args(argv)
    if a.mode in ('inner', 'ctest'):
        if not a.name:
            ap.error('%s needs a %s' % (a.mode, 'component' if a.mode == 'inner' else 'preset'))
        if a.only is not None or (a.mode == 'ctest' and a.budget is not None):
            ap.error('%s takes no %s' % (a.mode, '--only' if a.only is not None else '--budget'))
        return a.mode, a.name, a.budget, None
    if a.mode in TIERS and a.name:
        ap.error('unexpected argument %s' % a.name)
    tier = a.mode if a.mode in TIERS else a.name or 'last-line'
    if tier not in TIERS:
        ap.error('no tier %s: outer or last-line' % tier)
    names = TIERS[tier][0]
    if a.only is not None:
        only = a.only.split(',')
        unknown = [n for n in only if n not in names]
        if unknown:  # an empty selection would report that every stage has passed
            ap.error('no stage %s in %s: %s' % (', '.join(unknown), tier, ', '.join(names)))
        names = [n for n in names if n in only]
    return a.mode, tier, a.budget, names


def main():
    args = scope.configure(sys.argv[1:])
    mode, name, budget, names = parse(args)
    scope.announce()
    if mode == 'inner':
        if scope.CURRENT != 'full':
            sys.exit('--scope m5 is supported for outer, last-line, status and ctest')
        return inner(name.split(','), 300 if budget is None else budget)
    if mode == 'ctest':
        return run_ctest(name)
    tier = name
    budget = TIERS[tier][1] if budget is None else budget
    stages = [(n, STAGES[n]) for n in names]
    if mode == 'status':
        pending = 0
        for name, fn in stages:
            r = fn(Deadline(0), True)
            if r in (0, None):
                print('ci: [done] %s' % name)
            else:
                if r != 'runs every time':
                    pending += 1
                print('ci: [todo] %s: %s' % (name, r if isinstance(r, str) else '%d units' % r))
        print('ci: scope=%s: %s' % (scope.CURRENT,
                                    'every stage has passed at this tree' if not pending else
                                    '%d stages have work left' % pending))
        return 0 if not pending else 3
    start = time.monotonic()
    dl = Deadline(budget)
    failed, left = [], []
    for name, fn in stages:
        if dl.left() < MIN_START:
            print('ci: [left] %s (not started: the budget is spent)' % name)
            left.append(name)
            continue
        t = time.monotonic()
        r = as_result(fn(dl, False))
        secs = time.monotonic() - t
        label = {'ok': 'ok', 'clean': 'ok', 'FAIL': 'FAIL', 'left': 'left'}[r.state]
        print('ci: [%s] %s (%.0f s)%s%s' % (label, name, secs, (': ' + r.note) if r.note else '',
                                            '; log: ' + r.log if r.log and label == 'ok' else ''))
        for l in r.detail:
            print('    ' + l)
        if r.log and r.state in ('FAIL', 'left'):
            print('    log: ' + r.log)
        sys.stdout.flush()
        if r.state == 'FAIL':
            failed.append(name)
        elif r.state == 'left':
            left.append(name)
    with open('/proc/loadavg') as f:
        load = ' '.join(f.read().split()[:3])
    print('ci: %s (%.0f s, load %s)' % (
        verdict(failed, left, None if names == TIERS[tier][0] else names),
        time.monotonic() - start, load))
    return 1 if failed else 3 if left else 0


def verdict(failed, left, selected=None):
    """A tier's last line: the stages that failed and those left at the deadline, by name;
    or that every one passed (of a tier's, or only those --only SELECTED)."""
    said = []
    if failed:
        said.append('%d stages failed: %s' % (len(failed), ', '.join(failed)))
    if left:
        said.append('budget spent with %d stages left: %s; run again to continue'
                    % (len(left), ', '.join(left)))
    if said:
        return '; '.join(said)
    if selected is not None:
        return 'every stage selected has passed at this tree: ' + ', '.join(selected)
    return 'every stage has passed at this tree'


if __name__ == '__main__':
    sys.exit(main())
