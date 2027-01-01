#!/usr/bin/env python3
"""Three tiers of testing, each under its time limit (the owner, 2026-12-12; CLAUDE.md):

  inner COMPONENT   under 5 minutes, while developing: one module's files formatted, its
                    test targets built on linux-gcc, all its tests run
  outer             under 20 minutes, before a feature is called done: format, deps,
                    compliance, one compiler (linux-gcc-changed: the tests of the
                    components changed, and only their targets; none for documents),
                    clang-tidy on what changed since the last completed tidy
                    (tidy-changed), then linux-gcc-dependents: the changed components'
                    dependents, nearest first, as many as are predicted to fit in what
                    the budget leaves (tools/ci/dependents.py; every component after a
                    TREE_WIDE change); the verdict names those not reached, which the
                    last line runs. The libraries are tested alone to a degree that one
                    compiler gives confidence in a change (the owner, 2026-12-23)
  last-line         under 60 minutes, before a milestone is declared: the outer stages
                    in their whole-tree forms (linux-gcc's whole tree and tests, the
                    full tidy) and every other compiler and preset: linux-clang, TSan
                    (the threaded tests), FMA (the numeric tests), ASan, the kvm-x86_64
                    and QEMU images, cross targets, fuzzing, standalone libraries,
                    release and package checks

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
then runs only the units whose fingerprint differs from their last pass. In the last
line linux-gcc builds and tests the whole tree (examples, benchmarks and fuzz replays);
every other preset tests its LAST_SCOPE (the libraries' and hal's own tests; on
linux-aarch64 those whose code differs by architecture; on an image its QEMU tests) and
builds only the targets those tests name in their build-target labels, and a selected
test that names none fails the stage. Each of those presets has a share of the time
linux-gcc leaves (LAST_SHARES, by weight over the stages still to run) and takes its
scope's tests nearest the dependency root first while they are predicted to fit it
(stage_shared); the verdict names, per preset, the groups it did not reach. The other
stages after linux-gcc run on their shares too (under_share), tidy and standalone
nearest the dependency root first. fuzz builds its fuzz targets alone and gives each its
part of what is left of its share (of FUZZ_WALL outside a tier); the full tidy analyzes
each source once. When every failure of a preset stage is a QEMU test's timeout, each
runs again alone, as `run.py ctest` does: one that passes there counts as passed, and
the stage names it ("load timeout, passed alone: NAME (N s)").

A tier's budget is one run's length (the owner, 2026-12-23): a run that reaches it stops
starting work, lets ctest stop (--stop-time), and fails as over budget. Each ledger entry
names the run that recorded it, and an entry counts only for that run itself or once its
run completed inside the tier's budget (build/ci-state/runs.json): resuming a run the
budget stopped redoes its work, so a pass is always one run's. A failed or unfinished
unit is never recorded, so it runs again. A skipped test is recorded as skipped (and
listed), not as passed; the interop-runner stage fails when none of its cases ran.

usage: run.py inner COMPONENT[,...] [--budget S]       (300 s)
       run.py outer|last-line [--budget S] [--only STAGE,...]   (1200 s, 3600 s; a run
                               longer than the tier's own budget, under a larger
                               --budget, finishes but never counts for a later run)
       run.py status [outer|last-line] [--only STAGE,...]    what is left at this tree,
                               and the tier's last run: its time against the budget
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
error; 3 over budget: the deadline came first, a failure of the tier whose passes no
later run counts (status: work is left).
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import build_turn  # noqa: E402
import known_skips  # noqa: E402
from ci import cost, dependents, scope, stale, tidy_contracts  # noqa: E402
from mutate import held  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STATE = os.path.join(ROOT, 'build', 'ci-state')
LOGS = os.path.join(ROOT, 'build', 'ci-logs')
# A stage is not started with less time than this left: it would only be killed.
MIN_START = 15
JOBS = os.cpu_count() or 8


def physical_cores(path='/proc/cpuinfo'):
    """The physical cores this machine's threads share, from PATH's /proc/cpuinfo format
    ((physical id, core id) pairs); None when it names none (another OS, a VM that does
    not report them)."""
    try:
        pairs, phys, core = set(), None, None
        with open(path) as f:
            for line in f:
                if not line.strip():
                    if phys is not None and core is not None:
                        pairs.add((phys, core))
                    phys = core = None
                    continue
                key, sep, value = line.partition(':')
                if not sep:
                    continue
                if key.strip() == 'physical id':
                    phys = value.strip()
                elif key.strip() == 'core id':
                    core = value.strip()
        return len(pairs) or None
    except OSError:
        return None


def ctest_jobs():
    """The `-j N` of a ctest run: one job per physical core, at most JOBS. Two tests on
    one core's threads run slower than one each: on a 4-core, 8-thread machine 8 at once
    timed out the last line's whole-tree heaviest (fat_torn_test, kept_power_test), and
    at 4 the tree's tests take about as long. Empty when the kernel names no cores: the
    preset's own jobs then stand."""
    cores = physical_cores()
    return ['-j', str(min(JOBS, cores))] if cores else []

NUMERIC = ('^(fmath|linalg|color|wide|stability|timebase|robust|estimation|servo|clocksim'
           '|gpsdo)_test$')
TSAN = ('^(allocator_family|sync_rings|core_cache|executor|uring|topology_linux'
        '|net_crew_threads)_test(_[0-9]+)?$')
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


# The tier run in progress (main sets it): the run every ledger entry it records names.
RUN = None
# How many completed runs runs.json remembers; an entry of an older run runs again.
KEEP_RUNS = 500


def runs_path():
    return os.path.join(scope.state_dir(STATE), 'runs.json')


def load_runs():
    """runs.json: {'completed': [run ids], 'last': {tier: the last run's record}}."""
    try:
        with open(runs_path()) as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


class Ledger:
    def __init__(self, name):
        self.path = os.path.join(scope.state_dir(STATE), name + '.json')
        try:
            with open(self.path) as stream:
                self.data = json.load(stream)
        except (OSError, ValueError):
            self.data = {}
        self.completed = set(load_runs().get('completed', []))

    def counts(self, v):
        """Whether entry v counts: recorded by this run, or by one that completed inside
        its tier's budget. One with no run predates the record, so nothing says it did."""
        run = v.get('run')
        return run is not None and (run == RUN or run in self.completed)

    def done(self, key, fp):
        """Passed (or, for tests, skipped) with this fingerprint, in a run that counts."""
        v = self.data.get(key)
        return v is not None and v['fp'] == fp and self.counts(v)

    def record(self, key, fp, outcome='passed'):
        self.data[key] = {'fp': fp, 'outcome': outcome, 'run': RUN}

    def save(self):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        tmp = self.path + '.tmp'
        with open(tmp, 'w') as f:
            json.dump(self.data, f, indent=0, sort_keys=True)
        os.replace(tmp, self.path)


def run_cmd(cmd, log, timeout, cwd=ROOT, env=None):
    """Runs cmd, appending its output to log. Returns (status, timed_out). The whole
    process group is stopped at the timeout. A build of a preset waits for another one's in
    the same directory first, in this time; without a turn it counts as timed out."""
    if timeout <= 0:
        return None, True
    if cmd[:3] == ['cmake', '--build', '--preset']:
        began = time.monotonic()
        with build_turn.turn(os.path.join(ROOT, 'build', cmd[3]),
                             min(timeout, build_turn.BOUND)) as late:
            if late:
                print('[FAIL] build %s: %s' % (cmd[3], late), flush=True)
                return None, True
            return run_now(cmd, log, timeout - (time.monotonic() - began), cwd, env)
    return run_now(cmd, log, timeout, cwd, env)


def run_now(cmd, log, timeout, cwd, env):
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
        with open(log, errors='replace') as f:
            lines = f.read().splitlines()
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
    """ok: work done and passed; clean: nothing to do; FAIL; left: the deadline came first.
    UNREACHED: what a stage that fills the budget's remainder did not reach (named in the
    tier's verdict; not work left of the tier), and UNREACHED_SECONDS, the predicted wall
    seconds of reaching them (None: not known)."""

    def __init__(self, state, note='', log=None, detail=(), unreached=(),
                 unreached_seconds=None):
        self.state, self.note, self.log, self.detail = state, note, log, list(detail)
        self.unreached = list(unreached)
        self.unreached_seconds = unreached_seconds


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


# The presets that build their whole tree: every target compiles on linux-gcc. The
# others build what their selected tests run (selected_targets), in the last line their
# LAST_SCOPE.
WHOLE_TREE = ('linux-gcc',)


def listing(bdir, select):
    """ctest's `--show-only=json-v1` of the tests SELECT chooses in BDIR; None when ctest
    cannot list them."""
    p = subprocess.run(['ctest', '--show-only=json-v1'] + select, cwd=bdir, capture_output=True,
                       text=True)
    return None if p.returncode else json.loads(p.stdout)


def listed_tests(bdir, select):
    """The names of the tests SELECT chooses in BDIR ([] when ctest cannot list them)."""
    return [t['name'] for t in (listing(bdir, select) or {}).get('tests', [])]


def selected_targets(bdir, select, only=None):
    """(targets, unnamed) of the tests `select` chooses in the configured tree bdir (of
    them, those named in ONLY when given): the targets their build-target labels name (or,
    with none, the program the command runs from the tree), and the tests that name
    nothing to build, which is a registration defect (cmake/README.md, "Test labels"). A
    test labelled build-nothing needs nothing. None when ctest cannot list them."""
    p = subprocess.run(['ctest', '--show-only=json-v1'] + select, cwd=bdir, capture_output=True,
                       text=True)
    if p.returncode:
        return None
    targets, unnamed = set(), []
    for t in json.loads(p.stdout).get('tests', []):
        if only is not None and t['name'] not in only:
            continue
        labels = next((q['value'] for q in t.get('properties', []) if q['name'] == 'LABELS'), [])
        if 'build-nothing' in labels:
            continue
        named = [lb[len('build-target:'):] for lb in labels if lb.startswith('build-target:')]
        exe = (t.get('command') or [''])[0]
        if not named and exe.startswith(bdir + '/') and not exe.endswith('.py'):
            named = [os.path.basename(exe)]
        if named:
            targets.update(named)
        else:
            unnamed.append(t['name'])
    return sorted(targets), unnamed


def stage_build(preset, dl, dry, log=None, select=None, only=None, named=None):
    """Configure, then build: the whole tree for a WHOLE_TREE preset or with no SELECT,
    else the targets SELECT's tests need (of them, those ONLY names: the outer tier's
    changed components, on any preset), or the targets NAMED, a function of the
    configured tree, returns. None when built, else a Result (or, dry, a string)."""
    bdir = os.path.join(ROOT, 'build', preset)
    whole = named is None and (select is None or (preset in WHOLE_TREE and only is None))
    if dry:
        if not configured(preset):
            return 'not configured'
        targets = []
        if named is not None:
            targets = named()
            if not targets:
                return None
        elif not whole:
            found = selected_targets(bdir, select, only)
            if found is None:
                return 'ctest failed to list'
            targets, unnamed = found
            if unnamed:
                return '%d tests name no target to build' % len(unnamed)
            if not targets:
                return None
        p = subprocess.run(['ninja', '-C', bdir, '-n'] + targets, capture_output=True, text=True)
        return None if 'no work to do' in p.stdout else 'build out of date'
    log = log or fresh_log(preset)
    # Configured from the preset every time (seconds): ninja's own regeneration keeps the
    # cache, so a flag or variable the preset gained since the tree was configured would
    # never reach it.
    rc, late = run_cmd(['cmake', '--preset', preset], log, dl.left())
    if late:
        return Result('left', 'configure', log)
    if rc:
        return Result('FAIL', 'configure', log, excerpt(log))
    def build():
        if whole:
            return run_cmd(['cmake', '--build', '--preset', preset], log, dl.left()), None
        if named is not None:
            targets = named()
            with open(log, 'a') as out:
                out.write('ci: %s builds %d named targets\n' % (preset, len(targets)))
            if not targets:
                return (0, False), None
            return run_cmd(['cmake', '--build', '--preset', preset, '--target'] + targets,
                           log, dl.left()), None
        # The test list is read from an up-to-date configure: regenerate first.
        rc, late = run_cmd(['cmake', '--build', '--preset', preset, '--target', 'build.ninja'],
                           log, dl.left())
        if rc or late:
            return (rc, late), None
        found = selected_targets(bdir, select, only)
        if found is None:
            return (1, False), Result('FAIL', 'ctest -N', log, excerpt(log))
        targets, unnamed = found
        if unnamed:
            return (1, False), Result(
                'FAIL', '%d selected tests name no target to build (a build-target label, '
                'cmake/README.md): %s' % (len(unnamed), ', '.join(unnamed[:10])), log)
        with open(log, 'a') as out:
            out.write('ci: %s builds the %d targets its selected tests name\n'
                      % (preset, len(targets)))
        if not targets:
            return (0, False), None
        return run_cmd(['cmake', '--build', '--preset', preset, '--target'] + targets, log,
                       dl.left()), None
    (rc, late), refused = build()
    if refused:
        return refused
    if rc and not late and \
            "rebuilding 'build.ninja': subcommand failed" in open(log, errors='replace').read():
        # ninja's regeneration keeps the old cache, so a cache variable a preset gained
        # since this tree was configured never reaches it (kvm-x86_64 and
        # VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS, 2026-12-13): configure from the preset.
        rc, late = run_cmd(['cmake', '--preset', preset], log, dl.left())
        if not rc and not late:
            (rc, late), refused = build()
            if refused:
                return refused
    if late:
        return Result('left', 'build unfinished', log)
    if rc:
        return Result('FAIL', 'build', log, excerpt(log))
    # A build relinks test programs and libraries: the stats cached before it are of the
    # old files, so a fingerprint computed later in this process would name them and not
    # what runs (and what a fresh process, as status is, computes).
    _stat_cache.clear()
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


def test_units(preset, select, only=None):
    """(name, fingerprint) of the tests SELECT chooses (of them, those ONLY names)."""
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
        if only is not None and t['name'] not in only:
            continue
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
        cmd = t.get('command', [])
        # -o names what the command writes: a compiler test that writes its output
        # would otherwise change its own fingerprint every time it runs.
        written = {cmd[i + 1] for i in range(len(cmd) - 1) if cmd[i] == '-o'}
        paths = [a for a in cmd if a.startswith('/') and not a.startswith('/usr/')
                 and not a.startswith('/proc') and a not in written]
        # Only a test that runs Python executes tools/*.py: a change to a tool then
        # invalidates the tests that run one, not every binary or compiler test.
        python = any(a.endswith('.py') for a in cmd) or (
            bool(cmd) and os.path.basename(cmd[0]).startswith('python'))
        fp = sha(dependency_fingerprint(t, bdir, definer, dir_fingerprint, stat_of),
                 cmd, t.get('properties'), [(a, stat_of(a)) for a in paths],
                 tools_python_fp() if python else None, scope.CURRENT,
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
    record_history(lambda record: record.begin(ROOT, preset))
    with tempfile.TemporaryDirectory() as d:
        junit = os.path.join(d, 'junit.xml')  # which alone tells of the cases that skipped
        rc, out = ctest_streamed(['ctest', '--preset', preset] + ctest_jobs() + [
            '--no-tests=error', '--output-junit', junit] + known_skips.JUNIT_OUTPUT + select)
        record_history(lambda record: record.from_junit(ROOT, preset, junit)
                       if os.path.exists(junit) else
                       record.from_ctest_output(ROOT, preset, out))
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


def stage_preset(preset, select, dl, dry, must_run=False, only=None, tag=None):
    """The preset's selected tests whose fingerprint changed since they last passed (or
    were skipped); of them, those ONLY names when given (the changed components', or the
    last line's scope of the preset, whose targets alone are built). MUST_RUN: the stage
    fails unless at least one of them has passed, at their current fingerprints, rather
    than been skipped (the interop runner's cases skip without their Docker images). TAG
    names the selection's evidence (default: the preset, `-changed` with ONLY)."""
    ledger = Ledger('test-' + preset)
    if dry:
        b = stage_build(preset, dl, True, select=select, only=only)
        if b:
            return b
        units = test_units(preset, select, only)
        if units is None:
            return 'ctest failed to list'
        if not units:
            return no_tests_note(select)
        pending = [n for n, fp in units if not ledger.done(n, fp)]
        if not pending and must_run and not passed_now(ledger, units):
            return 'no case ran: all %d tests skipped' % len(units)
        return len(pending)
    log = fresh_log(preset)
    b = stage_build(preset, dl, False, log, select=select, only=only)
    if b:
        return b
    units = test_units(preset, select, only)
    if units is None:
        return Result('FAIL', 'ctest -N', log, excerpt(log))
    if not units:
        return Result('FAIL', no_tests_note(select), log)
    fps = dict(units)
    scope.evidence(STATE, tag or (preset if only is None else preset + '-changed'), fps)
    pending = [n for n, fp in units if not ledger.done(n, fp)]
    skipped_before = sorted(n for n, fp in units if ledger.done(n, fp) and
                            ledger.data[n]['outcome'] == 'skipped')
    if not pending:
        if must_run and not passed_now(ledger, units):
            return none_ran(units, skipped_before, log)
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
    record_history(lambda record: record.begin(ROOT, preset))
    run_cmd(['ctest', '--preset', preset] + ctest_jobs() +
            ['--tests-from-file', lst, '--stop-time', stop, '--output-junit', junit] +
            known_skips.JUNIT_OUTPUT,
            log, dl.left() + 30)
    passed, failed, skipped, left = 0, [], [], []
    seen, timed_out = set(), set()
    try:
        cases = ET.parse(junit).getroot().iter('testcase')
    except (OSError, ET.ParseError):
        cases = []
    for c in cases:
        name = c.get('name')
        seen.add(name)
        status = c.get('status')
        whole = status == 'run' and c.find('failure') is None
        if whole and not known_skips.junit_skipped(c):
            passed += 1
            ledger.record(name, fps[name])
        elif whole or status in ('notrun', 'disabled') or c.find('skipped') is not None:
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
                if 'Timeout' in msg:
                    timed_out.add(name)
    stopped = list(left)
    left += [n for n in pending if n not in seen]
    ledger.save()
    record_history(lambda record: record.from_junit(ROOT, preset, junit, pending, 'run.py',
                                                    stopped))
    alone = []
    if failed and timed_out.issuperset(failed) and labelled(preset, select, 'qemu') \
            .issuperset(failed):
        failed, late, alone = run_alone(preset, failed, fps, ledger, log, dl)
        left += late
        passed += len(alone)
    note = '%d of %d tests run, %d passed' % (len(seen), len(units), passed)
    if skipped:
        note += ', %d skipped (%s)' % (len(skipped), ', '.join(skipped[:5]))
    if alone:
        note += '; load timeout, passed alone: ' + ', '.join(alone)
    if failed:
        return Result('FAIL', note + '; failed: ' + ', '.join(failed[:10]), log, excerpt(log))
    if left:
        return Result('left', note + '; %d left' % len(left), log)
    if must_run and not passed_now(ledger, units):
        return none_ran(units, sorted(set(skipped) | set(skipped_before)), log)
    return Result('ok', note, log)


def record_history(call):
    """`call(the module tools/ci/history/record.py)`: a stage's results into the history of
    runs. Never fails the stage."""
    try:
        from ci.history import record
    except Exception:  # noqa: BLE001
        return
    call(record)


def labelled(preset, select, label):
    """The names of the tests SELECT chooses in PRESET's tree that carry LABEL."""
    tests = (listing(os.path.join(ROOT, 'build', preset), select) or {}).get('tests', [])
    return {t['name'] for t in tests
            if label in next((p['value'] for p in t.get('properties', ())
                              if p['name'] == 'LABELS'), [])}


def run_alone(preset, names, fps, ledger, log, dl):
    """When every failure of a run is a QEMU test's timeout (a guest that ran out of time
    beside the others), each of NAMES runs again alone, as `ci.sh build-test` does: one
    that passes timed out under load and is recorded as passed. (still failed, left at
    the deadline, '<name> (<seconds> s)' of each that passed alone)."""
    still, late, alone = [], [], []
    for name in names:
        start = time.monotonic()
        rc, stopped = run_cmd(['ctest', '--preset', preset, '-R', '^%s$' % re.escape(name),
                               '--output-on-failure'], log, dl.left() - 5)
        if stopped:
            late.append(name)
        elif rc == 0:
            ledger.record(name, fps[name])
            alone.append('%s (%.0f s)' % (name, time.monotonic() - start))
        else:
            still.append(name)
    ledger.save()
    return still, late, alone


def skipped_note(names):
    return '; skipped: %s' % ', '.join(names[:5]) if names else ''


def passed_now(ledger, units):
    """How many of (name, fingerprint) units have passed, not been skipped, at that
    fingerprint in a run that counts."""
    return sum(1 for n, fp in units
               if ledger.done(n, fp) and ledger.data[n]['outcome'] == 'passed')


def none_ran(units, skipped, log):
    return Result('FAIL', 'no case ran: all %d tests skipped (%s): a stage whose every case '
                  'skips tests nothing' % (len(units), ', '.join(skipped[:5])), log)


def include_dirs(entry):
    """The directories inside the tree a compile command searches for headers: its
    source's own directory and the -I, -isystem and -iquote directories that lie under
    ROOT (glued to the flag or in the next argument)."""
    args = entry.get('arguments')
    if args is None:
        args = shlex.split(entry.get('command', ''))
    base = entry['directory']
    dirs = {os.path.dirname(os.path.realpath(os.path.join(base, entry['file'])))}
    i = 0
    while i < len(args):
        a, d = args[i], None
        for flag in ('-I', '-isystem', '-iquote'):
            if a == flag and i + 1 < len(args):
                i += 1
                d = args[i]
                break
            if a.startswith(flag) and len(a) > len(flag):
                d = a[len(flag):]
                break
        if d is not None:
            real = os.path.realpath(os.path.join(base, d))
            if real == ROOT or real.startswith(ROOT + '/'):
                dirs.add(real)
        i += 1
    return sorted(dirs)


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
            # The preset does not build it, so ninja recorded no headers: the directories
            # its compile commands search stand for them, and the unit settles between
            # runs instead of running in every one.
            reach = [(d, dir_fingerprint(d))
                     for d in sorted({d for c in command for d in include_dirs(c)})]
            units.append((rel, sha(cfg, command, args, reach, stat_of(f))))
            continue
        units.append((rel, sha(cfg, command, args, stat_of(f),
                              [(h, stat_of(os.path.join(bdir, h))) for h in hdrs])))
    return units


def cross_tidy_args(preset):
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import check  # noqa: E402
    return check.gcc_cross_tidy_args(preset)


def tidy_sources():
    return [f for f in sources() if f.endswith('.cpp') and re.match(r'(libraries|hal)/', f)]


def tidy_groups(srcs):
    """{preset: sources} by the profile each source is analyzed with (component lint's)."""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import check  # noqa: E402
    groups = {}
    profiles = check.TIDY_CROSS | check.TIDY_MACHINE
    for f in srcs:
        preset = next((p for pre, p in profiles.items() if f.startswith(pre)),
                      'linux-clang')
        groups.setdefault(preset, []).append(f)
    return groups


def git_out(*args):
    p = subprocess.run(['git'] + list(args), cwd=ROOT, capture_output=True, text=True)
    return p.stdout.strip() if p.returncode == 0 else None


TIDY_BASES = 'tidy-bases'  # the stages ledger's list of {commit, run} a tidy completed at


CHANGED_BASES = 'changed-bases'  # the same for linux-gcc-changed's tests


def tidy_base(ledger, key=TIDY_BASES, what='tidy'):
    """The commit the last completed tidy (full or of the changes; or with KEY, WHAT) left
    the tree clean at: the newest in the ledger's list whose run counts. Else the branch's
    merge base with main; on main itself (or with no main), HEAD's first parent."""
    for b in reversed(ledger.data.get(key, [])):
        if ledger.counts(b) and git_out('cat-file', '-e', b['commit'] + '^{commit}') is not None:
            return b['commit'], 'the last completed ' + what
    head = git_out('rev-parse', 'HEAD')
    base = git_out('merge-base', 'HEAD', 'main')
    if base and base != head:
        return base, "the branch's merge base with main"
    return git_out('rev-parse', 'HEAD^1'), "HEAD's first parent"


def record_tidy_base(ledger, key=TIDY_BASES, tested_from=None):
    """Records HEAD as the stage KEY's next base; TESTED_FROM, the base its change was
    taken from this time (linux-gcc-dependents reads linux-gcc-changed's)."""
    head = git_out('rev-parse', 'HEAD')
    if head:
        bases = ledger.data.setdefault(key, [])
        bases.append(dict({'commit': head, 'run': RUN},
                          **({'from': tested_from} if tested_from else {})))
        del bases[:-20]
        ledger.save()


def changed_since(base):
    """The files (repository-relative) that differ between commit BASE and the working
    tree, untracked ones included; None when git cannot say."""
    diff = git_out('diff', '--name-only', base, '--') if base else None
    if diff is None:
        return None
    untracked = git_out('ls-files', '-o', '--exclude-standard') or ''
    return sorted(set(diff.split()) | set(untracked.split()))


# The outer tier tests the components a change touches, on linux-gcc, and not their
# dependents (the owner, 2026-12-23: "the different libraries should be independently
# testable to a high degree"); the last line's linux-gcc stage runs the whole tree. These
# files select every component, because every build and every selection reads them: the
# root CMake files, cmake/ (vtr.cmake's test registration and labels, the toolchains,
# registry.json) and the runner itself (tools/ci/, which chooses what runs).
TREE_WIDE = ('CMakeLists.txt', 'CMakePresets.json', 'cmake/', 'tools/ci/')
# Documents: a change to these alone builds nothing (deps, compliance and format read them).
DOC_DIRS = ('plan/', 'design/', 'research/', 'bug-reports/', 'showcases/')


def change_dirs(changed, components, has_cmake):
    """What a change to the files CHANGED (repository-relative) tests: None for every
    component, when one of them is TREE_WIDE; else the sorted directories owning the rest
    that are not documents: the deepest of COMPONENTS (repository-relative directories)
    holding the file, else its deepest ancestor below the root for which HAS_CMAKE (a
    predicate) is true. A file under neither (a tool's script, whose tests deps runs; a
    root dot-file) selects nothing."""
    dirs = set()
    for f in changed:
        if f in TREE_WIDE or f.startswith(tuple(t for t in TREE_WIDE if t.endswith('/'))):
            return None
        if f.endswith('.md') or f.startswith(DOC_DIRS):
            continue
        owner = max((c for c in components if f.startswith(c.rstrip('/') + '/')), key=len,
                    default=None)
        d = os.path.dirname(f)
        while owner is None and d:
            if has_cmake(d):
                owner = d
            d = os.path.dirname(d)
        if owner:
            dirs.add(owner.rstrip('/'))
    return sorted(dirs)


def tests_under(listing, dirs):
    """The names of the tests in a `ctest --show-only=json-v1` LISTING whose definition's
    backtrace passes through a file under one of DIRS (absolute)."""
    graph = listing.get('backtraceGraph', {})
    nodes, files = graph.get('nodes', []), graph.get('files', [])
    prefixes = tuple(d.rstrip('/') + '/' for d in dirs)
    names = []
    for t in listing.get('tests', []):
        n = t.get('backtrace')
        while n is not None and n < len(nodes):
            if files[nodes[n]['file']].startswith(prefixes):
                names.append(t['name'])
                break
            n = nodes[n].get('parent')
    return names


class Change:
    """What changed for a stage keyed on KEY in the stages ledger: the files since its
    last completed run (else the merge base with main), the linux-gcc manifest and the
    owning directories (change_dirs: None after a tree-wide change). `early` is set
    instead when the stage ends before testing: a Result, or for a dry run a value.
    With ALSO (a stages-ledger key), the change also holds what changed since the base
    the newest counting run of that stage took its change from: linux-gcc-dependents
    tests the dependents of everything linux-gcc-changed tested or deferred to it, even
    when its own base is newer (it has no record yet, and falls back to HEAD's first
    parent, as on main after a merge)."""

    def __init__(self, dl, dry, key, what, also=None):
        self.stages, self.early = Ledger('stages'), None
        self.base, why = tidy_base(self.stages, key, what)
        self.changed = changed_since(self.base)
        self.bdir = os.path.join(ROOT, 'build', 'linux-gcc')
        if self.changed is None:
            self.early = 'git cannot diff' if dry else Result(
                'FAIL', 'git cannot diff against %s (%s)' % (self.base, why))
            return
        other = next((b['from'] for b in reversed(self.stages.data.get(also, []))
                      if 'from' in b and self.stages.counts(b)), None) if also else None
        if other and other != self.base:
            more = changed_since(other)
            if more is None:
                self.early = 'git cannot diff' if dry else Result(
                    'FAIL', 'git cannot diff against %s (%s)' % (other, also))
                return
            self.changed = sorted(set(self.changed) | set(more))
            why += "; with linux-gcc-changed's since %s" % other[:10]
        if not configured('linux-gcc'):
            if dry:
                self.early = 'not configured'
                return
            rc, late = run_cmd(['cmake', '--preset', 'linux-gcc'],
                               fresh_log('linux-gcc-configure'), dl.left())
            if rc or late:
                self.early = Result('left' if late else 'FAIL', 'configure')
                return
        try:
            with open(os.path.join(self.bdir, 'vtr-manifest.json')) as stream:
                self.manifest = json.load(stream)
        except (OSError, ValueError):
            self.early = 'no manifest' if dry else Result(
                'FAIL', 'no vtr-manifest.json in ' + self.bdir)
            return
        self.components = [os.path.relpath(c['dir'], ROOT) for c in self.manifest]
        self.dirs = change_dirs(self.changed, self.components,
                                lambda d: os.path.exists(os.path.join(ROOT, d,
                                                                      'CMakeLists.txt')))
        self.head = '%d files changed since %s (%s)' % (len(self.changed),
                                                       (self.base or '')[:10], why)


def stage_changed(dl, dry):
    """The outer tier's linux-gcc stage: the tests of the components changed since the
    last completed run of it (else the merge base with main), and only the targets they
    name; none for documents alone, nor after a TREE_WIDE change, whose components are
    all linux-gcc-dependents'. Recorded in linux-gcc's test ledger, so the last line's
    whole-tree stage reruns only what this did not pass."""
    preset, select = 'linux-gcc', selection('linux-gcc')
    ch = Change(dl, dry, CHANGED_BASES, 'linux-gcc-changed')
    if ch.early is not None:
        return ch.early
    stages, dirs, head, bdir = ch.stages, ch.dirs, ch.head, ch.bdir
    if dirs is None:
        if not dry:
            record_tidy_base(stages, CHANGED_BASES, ch.base)
        return 0 if dry else Result('clean', head + ': a tree-wide file: every component is '
                                    'a dependent, tested nearest first by linux-gcc-dependents')
    if not dirs:
        if not dry:
            record_tidy_base(stages, CHANGED_BASES, ch.base)
        return 0 if dry else Result('clean', head + ': no component changed')
    p = subprocess.run(['ctest', '--show-only=json-v1'] + select, cwd=bdir,
                       capture_output=True, text=True)
    if p.returncode:
        return 'ctest failed to list' if dry else Result('FAIL', 'ctest -N')
    only = set(tests_under(json.loads(p.stdout), [os.path.join(ROOT, d) for d in dirs]))
    head += ': %d tests of %s' % (len(only), ', '.join(dirs[:6]) +
                                  (' and %d more' % (len(dirs) - 6) if len(dirs) > 6 else ''))
    if not only:
        if not dry:
            record_tidy_base(stages, CHANGED_BASES, ch.base)
        return 0 if dry else Result('clean', head + ' (no test is defined there; the last '
                                    "line's linux-gcc builds them)")
    r = stage_preset(preset, select, dl, dry, only=only)
    if dry:
        return r
    if r.state in ('ok', 'clean'):
        record_tidy_base(stages, CHANGED_BASES, ch.base)
    r.note = head + '; ' + r.note
    return r


DEPENDENTS_BASES = 'dependents-bases'  # the same for linux-gcc-dependents, when it reached all
FILLS = 'fills what the budget leaves'  # status: a stage that is never work left


def definer_of(test, nodes, files):
    """The directory whose CMakeLists.txt defined TEST (a ctest JSON entry): the first
    file up its backtrace that is not one of cmake/'s helpers; None when there is none."""
    n = test.get('backtrace')
    while n is not None and n < len(nodes):
        f = files[nodes[n]['file']]
        if not f.startswith(os.path.join(ROOT, 'cmake') + '/'):
            return os.path.dirname(f)
        n = nodes[n].get('parent')
    return None


def test_groups(listing_json, components, bdir):
    """{owner directory: {test: [targets its build-target labels name, else its
    program]}} of a ctest LISTING, by dependents.owner over COMPONENTS."""
    graph = listing_json.get('backtraceGraph', {})
    nodes, files = graph.get('nodes', []), graph.get('files', [])
    groups = {}
    for t in listing_json.get('tests', []):
        d = definer_of(t, nodes, files)
        g = dependents.owner(os.path.relpath(d, ROOT) if d else '.', components)
        labels = next((q['value'] for q in t.get('properties', []) if q['name'] == 'LABELS'), [])
        named = [lb[len('build-target:'):] for lb in labels if lb.startswith('build-target:')]
        exe = (t.get('command') or [''])[0]
        if not named and 'build-nothing' not in labels and exe.startswith(bdir + '/'):
            named = [os.path.basename(exe)]
        groups.setdefault(g, {})[t['name']] = named
    return groups


def dependents_work(order, groups, bdir, ledger, fps, costs):
    """{group: (the commands ninja would run for its targets, the seconds of its tests
    that would run: all of them when it has something to build, else those not passed
    at their fingerprints)}."""
    work = {}
    for g in order:
        targets = sorted({x for ts in groups[g].values() for x in ts})
        cmds = cost.ninja_commands(bdir, targets) or []
        names = [n for n in groups[g] if cmds or not ledger.done(n, fps.get(n))]
        work[g] = (cmds, cost.test_seconds(names, costs))
    return work


def stage_dependents(dl, dry):
    """The outer tier's last stage: after the changed components' own tests passed, the
    tests of their dependents, nearest first, while they are predicted to fit in what the
    budget leaves (tools/ci/dependents.py); every component after a TREE_WIDE change. What
    it does not reach is listed in the tier's verdict; the last line's linux-gcc runs it.
    Its base advances at every run that gets past the changed components' own tests and
    fails none: the next outer run starts from the next change, not from this backlog.
    Its change also holds linux-gcc-changed's (Change's ALSO), so a tree-wide change that
    stage deferred here is tree-wide here too. It fails, rather than passing having tested
    nothing, when the changed components' own tests have not passed at this tree, and
    when no test of a tree-wide change fit what the budget left."""
    if dry:
        return FILLS
    preset, select = 'linux-gcc', selection('linux-gcc')
    ch = Change(dl, dry, DEPENDENTS_BASES, 'linux-gcc-dependents', also=CHANGED_BASES)
    if ch.early is not None:
        return ch.early
    if ch.dirs == []:
        record_tidy_base(ch.stages, DEPENDENTS_BASES)
        return Result('clean', ch.head + ': no component changed')
    tree_wide, own_dirs = ch.dirs is None, set(ch.dirs or ())
    listed = listing(ch.bdir, select)
    if listed is None:
        return Result('FAIL', 'ctest -N')
    groups = test_groups(listed, ch.components, ch.bdir)
    changed = {c['name'] for c in ch.manifest if os.path.relpath(c['dir'], ROOT) in own_dirs}
    if not tree_wide and not changed:
        record_tidy_base(ch.stages, DEPENDENTS_BASES)
        return Result('clean', ch.head + ': no library changed, so no dependent')

    def uses(app, dirs):
        targets = sorted({x for ts in groups[app].values() for x in ts})
        return dependents.mentions(cost.ninja_commands(ch.bdir, targets, cold=True) or [],
                                   dirs)
    order = [g for g in dependents.candidates(groups, ch.manifest, ROOT, changed, tree_wide,
                                              uses) if g not in own_dirs]
    ledger = Ledger('test-' + preset)
    own = {n for g in own_dirs for n in groups.get(g, {})}
    fps = dict(test_units(preset, select, own | {n for g in order for n in groups[g]}) or [])
    unpassed = sorted(n for n in own if not ledger.done(n, fps.get(n)))
    if unpassed:
        # Not a pass: the change's own tests did not run here (linux-gcc-changed failed, was
        # left, or was not selected), so the tier tested nothing of it.
        return Result('FAIL', ch.head + ": not started: the changed components' own tests "
                      'have not all passed at this tree (%d: %s)' % (
                          len(unpassed), ', '.join(unpassed[:5])), unreached=order)
    prices, costs = cost.tree_prices(ch.bdir), cost.test_costs(ch.bdir)
    done, rounds, left, timing = [], 0, order, []
    while left:
        work = dependents_work(left, groups, ch.bdir, ledger, fps, costs)
        done += [g for g in left if not (work[g][0] or work[g][1])]  # built and passed
        left = [g for g in left if work[g][0] or work[g][1]]
        priced = {c: prices.of(c) for cmds, _ in work.values() for c in cmds}
        taken, left = dependents.choose(left, work, priced, dl.left() - dependents.STOP, JOBS)
        if not taken:
            break
        rounds += 1
        tests = {n for g in taken for n in groups[g]}
        guess = dependents.ROUND + dependents.predict(
            {c for g in taken for c in work[g][0]}, [s for g in taken for s in work[g][1]],
            priced, JOBS)
        began = time.monotonic()
        r = as_result(stage_preset(preset, select, Deadline(dl.left() - dependents.STOP),
                                   False, only=tests))
        timing.append('%.0f s predicted, %.0f s taken' % (guess, time.monotonic() - began))
        if r.state == 'FAIL':
            r.note = '%s: %d dependents of round %d (%s): %s' % (
                ch.head, len(taken), rounds, ', '.join(taken[:6]), r.note)
            r.unreached = left
            return r
        if r.state == 'left':  # stopped short of the deadline: what did not pass is unreached
            ledger = Ledger('test-' + preset)
            fps = dict(test_units(preset, select, tests) or [])
            cut = [g for g in taken if any(not ledger.done(n, fps.get(n)) for n in groups[g])]
            done += [g for g in taken if g not in cut]
            left = cut + left
            break
        done += taken
        ledger = Ledger('test-' + preset)
        fps.update(dict(test_units(preset, select, {n for g in left for n in groups[g]}) or []))
    if tree_wide and not rounds and left:
        # linux-gcc-changed deferred every test to this stage: a run that tested none of
        # them did not test the change, whatever it passed before (the lead, 2026-12-24).
        return Result('FAIL', '%s: a tree-wide change, and no dependent fit what the '
                      'budget left: none of its tests ran' % ch.head, unreached=left)
    reach = None
    if left and all(g in work for g in left):  # what a round of them all would take
        reach = dependents.ROUND + dependents.predict(
            {c for g in left for c in work[g][0]}, [s for g in left for s in work[g][1]],
            priced, JOBS)
    # Advanced whatever was reached (the lead, 2026-12-24): what this run did not reach is
    # the last line's, never a backlog for the next outer run.
    record_tidy_base(ch.stages, DEPENDENTS_BASES)
    note = '%s: %d of %d dependents tested in %d rounds%s%s' % (
        ch.head, len(done), len(done) + len(left), rounds,
        ' (%s)' % '; '.join(timing) if timing else '',
        '' if not left else '; not reached in the budget, left to the last line: %d (%s)' % (
            len(left), ', '.join(left[:6]) + (' and more' if len(left) > 6 else '')))
    return Result('ok' if rounds else 'clean', note, unreached=left, unreached_seconds=reach)


def object_headers(bdir):
    """{source (real path): set of header real paths} from the tree's compile database
    and ninja's recorded dependencies, over every object compiled from the source."""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from ci.tidy_cache import compile_variants  # noqa: E402
    try:
        with open(os.path.join(bdir, 'compile_commands.json')) as stream:
            db = json.load(stream)
    except (OSError, ValueError):
        return {}
    p = subprocess.run(['ninja', '-C', bdir, '-t', 'deps'], capture_output=True, text=True)
    deps, cur = {}, None
    for line in p.stdout.splitlines():
        if line and not line.startswith(' '):
            cur = line.split(':', 1)[0]
            deps[cur] = []
        elif line.strip() and cur:
            deps[cur].append(line.strip())
    out = {}
    for source, commands in compile_variants(db).items():
        hdrs = set()
        for c in commands:
            obj = os.path.relpath(os.path.join(c['directory'], c.get('output', '')), bdir)
            hdrs.update(os.path.realpath(os.path.join(bdir, h)) for h in deps.get(obj, ()))
        out[source] = hdrs
    return out


def cover_headers(headers, includes):
    """A small set of sources that together include every header of HEADERS that any
    does: greedy, the source including the most still uncovered headers first, ties by
    name. (chosen sources, headers no source includes)."""
    left, chosen = set(headers), []
    while left:
        best = max(sorted(includes), key=lambda s: len(includes[s] & left), default=None)
        if best is None or not includes[best] & left:
            break
        chosen.append(best)
        left -= includes[best]
    return chosen, sorted(left)


def stage_tidy_changed(dl, dry):
    """The outer tier's tidy: the library and hal sources changed since the last completed
    tidy, and for each changed header one source that includes it (linux-gcc's recorded
    dependencies, built earlier in the tier), so a header is analyzed once and not once
    for every source that includes it. Each with its profile, as the full tidy (the last
    line's) does; a source the compile database lacks is left to its compiler contract
    test, which the last line runs."""
    stages = Ledger('stages')
    base, why = tidy_base(stages)
    changed = changed_since(base)
    if changed is None:
        return 'git cannot diff' if dry else Result('FAIL', 'git cannot diff against %s (%s)'
                                                    % (base, why))
    srcs = tidy_sources()
    if not srcs:
        return 'no sources listed' if dry else Result('FAIL', 'no sources listed by git ls-files')
    in_scope = set(srcs)
    direct = [f for f in changed if f in in_scope]
    headers = [os.path.realpath(os.path.join(ROOT, f)) for f in changed
               if f.endswith(('.hpp', '.h', '.ipp', '.inc')) and os.path.exists(
                   os.path.join(ROOT, f))]
    includes = {}
    if headers:
        real = {os.path.realpath(os.path.join(ROOT, f)): f for f in srcs}
        for source, hdrs in object_headers(os.path.join(ROOT, 'build', 'linux-gcc')).items():
            if source in real:
                includes[real[source]] = hdrs
    covering, uncovered = cover_headers(headers, includes)
    chosen = sorted(set(direct) | set(covering))
    if dry:
        return len(chosen)
    note = '%d changed since %s (%s): %d sources, %d for %d changed headers' % (
        len(changed), (base or '')[:10], why, len(direct), len(covering), len(headers))
    if uncovered:
        note += ', %d headers no tidied source includes' % len(uncovered)
    if not chosen:
        record_tidy_base(stages)
        return Result('clean', note)
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import check  # noqa: E402
    units, left_out = [], []
    for preset, files in tidy_groups(chosen).items():
        if check.absent_here(preset):
            left_out += files
            continue
        bdir = os.path.join(ROOT, 'build', preset)
        log = fresh_log('tidy-configure-' + preset)
        cmd = (['cmake', '--build', '--preset', preset, '--target', 'build.ninja']
               if configured(preset) else ['cmake', '--preset', preset])
        rc, late = run_cmd(cmd, log, dl.left())
        if late or rc:
            return Result('left' if late else 'FAIL', 'tidy metadata', log, excerpt(log))
        with open(os.path.join(bdir, 'compile_commands.json')) as stream:
            compiled = {os.path.realpath(os.path.join(e['directory'], e['file']))
                        for e in json.load(stream)}
        args = cross_tidy_args(preset)
        for rel in files:
            if os.path.realpath(os.path.join(ROOT, rel)) not in compiled:
                left_out.append(rel)
            else:
                units.append((preset + ':' + rel, None, (bdir, rel, args)))
    if left_out:
        note += '; %d left to the last line (no compile command here: %s)' % (
            len(left_out), ', '.join(left_out[:3]))
    log = fresh_log('tidy-changed')
    def work(arg, dl):
        bdir, rel, args = arg
        return run_capture(['clang-tidy-20', '-p', bdir, '--quiet', rel] + args, dl)
    scratch = Ledger('tidy-changed')  # pool_run records; nothing reads it back
    result = as_result((pool_run(units, work, dl, scratch, log), log))
    if result.state == 'ok':
        record_tidy_base(stages)
    result.note = note + '; ' + result.note
    return result


def one_variant_db(bdir, preset):
    """A directory holding BDIR's compile database with one command per source, the
    first: clang-tidy analyzes a source once for each command the database has for it, and
    a source compiled into several test variants (other defines, the same code) costs
    that many analyses (237 of 1,191 on 2026-12-24). Outer's tidy-changed keeps every
    variant."""
    with open(os.path.join(bdir, 'compile_commands.json')) as f:
        entries = json.load(f)
    seen, kept = set(), []
    for e in entries:
        source = os.path.realpath(os.path.join(e['directory'], e['file']))
        if source not in seen:
            seen.add(source)
            kept.append(e)
    out = os.path.join(scope.state_dir(STATE), 'tidy-db', preset)
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'compile_commands.json.tmp'), 'w') as f:
        json.dump(kept, f)
    os.replace(os.path.join(out, 'compile_commands.json.tmp'),
               os.path.join(out, 'compile_commands.json'))
    return out


def stage_tidy(dl, dry):
    """Analyze each source with the same supported profile as component lint."""
    srcs = tidy_sources()
    if not srcs:
        return 'no sources listed' if dry else Result('FAIL', 'no sources listed by git ls-files')
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import check  # noqa: E402
    from ci.tidy_contracts import ast_sources  # noqa: E402
    groups = tidy_groups(srcs)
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
        db = bdir if dry else one_variant_db(bdir, preset)
        for rel, fp in selected:
            key = preset + ':' + rel
            if not ledger.done(key, fp):
                units.append((key, fp, (db, rel, args)))
    if dry:
        if missing:
            return '%d files; not built: %s' % (len(units), ', '.join(missing))
        return len(units)
    if missing:
        return Result('FAIL', 'tidy profiles not configured: ' + ', '.join(missing))
    if not units:
        record_tidy_base(Ledger('stages'))
        return Result('clean', 'unchanged; %d compiler contract tests current' % contracts + absent)
    log = fresh_log('tidy')
    def work(arg, dl):
        bdir, rel, args = arg
        return run_capture(['clang-tidy-20', '-p', bdir, '--quiet', rel] + args, dl)
    # Nearest the dependency root first: what a share stops is the components above.
    owner, rank = owners_by_root()
    units.sort(key=lambda u: rank(os.path.dirname(u[2][1])))
    result = shared_pool('tidy', units, work, dl, ledger, log,
                         lambda key: owner(os.path.dirname(key.split(':', 1)[1])))
    if result.state == 'ok':
        record_tidy_base(Ledger('stages'))  # outer's tidy-changed starts from here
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
            # A configure the deadline stopped, or one that failed, would leave its cache
            # behind: its half-written compiler check says the compiler has no features, and
            # the next run's configure trusts it. Start the next attempt from nothing.
            shutil.rmtree(b, ignore_errors=True)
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
    _, rank = owners_by_root()  # nearest the dependency root first
    units.sort(key=lambda u: rank(os.path.relpath(u[2][1], ROOT)))
    return shared_pool('standalone', units, work, dl, ledger, log,
                       lambda key: os.path.relpath(comps[key]['dir'], ROOT))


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


FUZZ_WALL = 180  # seconds of the last line's fuzzing, however many targets there are
FUZZ_LEAST = 5  # a target's least seconds: below this, a run barely leaves its seeds


def fuzz_targets(bdir):
    """The fuzz targets of the configured tree BDIR: each has the `<binary>.corpus` sidecar
    vtr_fuzz writes at configure, and its binary's name is the target's."""
    return sorted({f[:-len('.corpus')] for _, _, files in os.walk(bdir) for f in files
                   if f.endswith('_fuzz.corpus')})


def fuzz_seconds(count, each, wall=FUZZ_WALL):
    """Each of COUNT targets' seconds: EACH, or its part of WALL seconds when JOBS at a
    time would take longer (WALL over the rounds of JOBS targets); a part is never under
    FUZZ_LEAST."""
    if not count:
        return each
    rounds = -(-count // JOBS)
    return min(each, max(FUZZ_LEAST, int(wall) // rounds))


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
        b = stage_build('linux-fuzz', dl, True, named=lambda: fuzz_targets(bdir))
        return b or len(units_now()[0])
    log = fresh_log('fuzz')
    # Only the fuzz targets: a fifth of the tree's cold build (1,484 of 7,179 CPU-s on
    # 2026-12-24), whose tests and benchmarks the sanitizer presets run.
    b = stage_build('linux-fuzz', dl, False, log, named=lambda: fuzz_targets(bdir))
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
    # In the last line the targets share what is left of the stage's share once they
    # have built (dl is the share there), else FUZZ_WALL.
    wall = max(0, int(dl.left()) - dependents.STOP) if 'fuzz' in AHEAD else FUZZ_WALL
    secs = fuzz_seconds(len(units), int(os.environ.get('VTR_FUZZ_SECONDS', '20')), wall)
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


def always_stage(name, *args):
    """A stage that takes seconds and reads the whole tree: deps, compliance; ARGS go to
    `ci.sh NAME`."""
    def stage(dl, dry):
        if dry:
            return 'runs every time'
        log = fresh_log(name)
        rc, late = run_cmd([os.path.join(ROOT, 'tools', 'ci.sh'), name] + list(args), log,
                           dl.left())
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
    # From the preset, so a cache variable it gained reaches the tree (stage_build).
    rc, late = run_cmd(['cmake', '--preset', 'linux-gcc'], log, dl.left())
    if late:
        return Result('left', '', log)
    return Result('FAIL', '', log, excerpt(log)) if rc else Result('ok', '', log)


def boot_fp():
    return sha(stat_of(os.path.join(ROOT, 'build/kvm-x86_64/vtr/x86_64-uefi/boot_smoke.img')),
               stat_of(os.path.join(ROOT, 'tests/integration/netns_probe.py')))


# The last line's selection on every preset but linux-gcc (the lead, 2026-12-24, from the
# owner's 2026-12-23 words: "the different libraries should be independently testable to
# a high degree that e2e integration tests across a half dozen compilers isn't needed"):
# linux-gcc builds and tests the whole tree; each other preset tests what differs there,
# and builds only that. OWN: the tests the libraries and hal define for themselves, not
# their examples, benchmarks, footprint images, twins or interop runs. ARCH: of those, the
# components with code that differs by architecture (an intrinsic, an atomic, a byte
# order, the unwinder, the barrier) and the numeric tests. QEMU: an image's boot tests.
OWN_DIRS = ('libraries/', 'hal/')
OWN_DROPPED = frozenset({'example', 'bench-smoke', 'footprint', 'm1', 'sim', 'interop',
                         'interop-runner', 'quiet', 'long', 'tools'})
ARCH_DIRS = (
    'hal/aarch64/', 'hal/barrier/', 'hal/cadence/', 'hal/e1000/', 'hal/hyperv/',
    'hal/virtio/', 'hal/xhci/', 'libraries/core/allocators/', 'libraries/core/buffer/',
    'libraries/core/core/', 'libraries/core/fmath/', 'libraries/core/log/',
    'libraries/core/parse/', 'libraries/core/sync/', 'libraries/core/throw-trace/',
    'libraries/core/unwind/', 'libraries/io/executor/', 'libraries/media/text-grid/',
    'libraries/net/http/', 'libraries/net/ip/', 'libraries/security/crypto/')
LAST_SCOPE = {'linux-clang': 'own', 'linux-asan': 'own', 'linux-tsan': 'own',
              'linux-fma': 'own', 'linux-aarch64': 'arch', 'kvm-x86_64': 'qemu',
              'kvm-x86_64-1core': 'qemu', 'qemu-aarch64': 'qemu',
              'qemu-aarch64-kernel': 'qemu', 'qemu-cortex-m': 'qemu', 'qemu-riscv32': 'qemu'}


def test_labels(test):
    return next((p['value'] for p in test.get('properties', ()) if p['name'] == 'LABELS'), [])


def scoped(listed, scope):
    """The names of a ctest LISTING's tests that the last line's SCOPE takes."""
    graph = listed.get('backtraceGraph', {})
    nodes, files = graph.get('nodes', []), graph.get('files', [])
    numeric = re.compile(NUMERIC)
    names = set()
    for t in listed.get('tests', []):
        labels = set(test_labels(t))
        if scope == 'qemu':
            if 'qemu' in labels:
                names.add(t['name'])
            continue
        d = definer_of(t, nodes, files)
        rel = os.path.relpath(d, ROOT) + '/' if d else ''
        if labels & OWN_DROPPED or not rel.startswith(OWN_DIRS):
            continue
        if scope == 'own' or rel.startswith(ARCH_DIRS) or numeric.match(t['name']):
            names.add(t['name'])
    return names


def preset_stage(p):
    if p not in LAST_SCOPE:
        return lambda dl, dry: stage_preset(p, selection(p), dl, dry)

    def stage(dl, dry):
        if dry and not configured(p):
            return 'not configured'
        if not dry:
            # The scope is read from the tests this configure defines (stage_build
            # configures again, in seconds).
            log = fresh_log(p)
            rc, late = run_cmd(['cmake', '--preset', p], log, dl.left())
            if late or rc:
                return Result('left' if late else 'FAIL', 'configure', log, excerpt(log))
        listed = listing(os.path.join(ROOT, 'build', p), selection(p))
        if listed is None:
            return 'ctest failed to list' if dry else Result('FAIL', 'ctest -N')
        if dry:
            return stage_preset(p, selection(p), dl, dry, only=scoped(listed, LAST_SCOPE[p]),
                                tag=p)
        return stage_shared(p, listed, scoped(listed, LAST_SCOPE[p]), dl)
    return stage


# The last line's cut (the lead, 2026-12-24, from Claude's proposal; the alternatives were
# linux-clang folded into linux-asan, or linux-gcc cut to its own scope): linux-gcc's
# whole tree first, then each stage below takes a share of the time left, by these
# weights over the weighted stages still to run (AHEAD); a preset takes, in its scope,
# the tests nearest the dependency root first while they are predicted to fit its share
# (dependents.choose), and the verdict names per preset the groups it did not reach. The
# other weighted stages run on the tier's deadline: their weight is the time kept back
# for them.
LAST_SHARES = {
    'linux-clang': 200, 'linux-tsan': 30, 'linux-fma': 30, 'kvm-x86_64': 60,
    'linux-asan': 300, 'kvm-x86_64-1core': 60, 'qemu-aarch64': 60,
    'qemu-aarch64-kernel': 60, 'qemu-cortex-m': 60, 'qemu-riscv32': 60, 'tidy': 200,
    'linux-aarch64': 100, 'boot-netns': 20, 'fuzz': 60, 'release': 20, 'packages': 20,
    'standalone': 20, 'interop-runner': 20}
AHEAD = []  # the stages of the running tier not yet finished, this one first (main sets it)


def share(name, dl):
    """The seconds of the deadline DL's time left that the stage NAME may use: its weight
    over those of the weighted stages AHEAD (itself always among them)."""
    ahead = {n for n in AHEAD if n in LAST_SHARES} | {name}
    return dl.left() * LAST_SHARES[name] / sum(LAST_SHARES[n] for n in ahead)


def stage_shared(preset, listed, names, dl):
    """PRESET's tests NAMES (of its ctest LISTED) within its share of the last line: by
    owner (test_groups), nearest the dependency root first (the manifest's order, then
    the applications by name), in rounds of what dependents.choose predicts to fit, as
    linux-gcc-dependents does. On linux-clang the compiler-contract tests run first, in
    a round of their own (tidy's prerequisite, tidy_contracts.ast_sources). When nothing
    fits at the first round, the cheapest group runs, inside the tier's deadline, so
    each preset runs something. A round's work ends dependents.STOP seconds before its
    share does. The groups not reached are the result's `unreached`, as
    PRESET:GROUP."""
    bdir, select = os.path.join(ROOT, 'build', preset), selection(preset)
    try:
        with open(os.path.join(bdir, 'vtr-manifest.json')) as stream:
            manifest = json.load(stream)
    except (OSError, ValueError):
        return Result('FAIL', 'no vtr-manifest.json in ' + bdir)
    components = [os.path.relpath(c['dir'], ROOT) for c in manifest]
    groups = {}
    for g, tests in test_groups(listed, components, bdir).items():
        mine = {n: t for n, t in tests.items() if n in names}
        if mine:
            groups[g] = mine
    order = dependents.candidates(groups, manifest, ROOT, set(), True, lambda a, d: True)
    # tidy's prerequisite (linux-clang alone; tidy_contracts.ast_sources): a source
    # outside the compile database is compiled by the tests taking it as an argument
    # (tidy_contracts.required), so those tests go first, in a round of their own: a
    # share that ends before the scope does still leaves the tidy them. The round runs
    # them alone, not the whole groups holding them: the groups' other tests are the
    # share's to fit.
    contracts = set()
    if preset == 'linux-clang':
        srcs = tidy_groups(tidy_sources()).get('linux-clang', [])
        contracts = tidy_contracts.required(bdir, srcs, listed.get('tests', []))
    due = {g for g in order if contracts.intersection(groups[g])}
    mine = share(preset, dl)
    sdl = Deadline(max(0, min(mine, dl.left()) - dependents.STOP))
    ledger = Ledger('test-' + preset)
    fps = dict(test_units(preset, select, set(names)) or [])
    gcc = os.path.join(ROOT, 'build', 'linux-gcc')
    reference = cost.tree_prices(gcc).real_compiles(
        cost.ninja_commands(gcc, ['all'], cold=True) or [])
    prices, costs = cost.tree_prices(bdir, reference), cost.test_costs(bdir)
    done, rounds, left, timing = [], 0, order, []
    while left:
        work = dependents_work(left, groups, bdir, ledger, fps, costs)
        done += [g for g in left if not (work[g][0] or work[g][1])]  # built and passed
        left = [g for g in left if work[g][0] or work[g][1]]
        priced = {c: prices.of(c) for cmds, _ in work.values() for c in cmds}
        taken, rest = dependents.choose(left, work, priced, sdl.left(), JOBS)
        contract_round = not rounds and any(g in due for g in left)
        if contract_round:
            taken = [g for g in left if g in due]
            rest = [g for g in left if g not in due]
        rdl = sdl
        if not taken and not rounds and left:
            def guess_of(g):
                return dependents.ROUND + dependents.predict(set(work[g][0]),
                                                             list(work[g][1]), priced, JOBS)
            cheapest = min(left, key=guess_of)
            if guess_of(cheapest) <= dl.left() - dependents.STOP:
                taken, rest = [cheapest], [g for g in left if g != cheapest]
                rdl = Deadline(dl.left() - dependents.STOP)
        left = rest
        if not taken:
            break
        rounds += 1
        tests = {n for g in taken for n in groups[g]}
        if contract_round:
            tests &= contracts
        guess = dependents.ROUND + dependents.predict(
            {c for g in taken for c in work[g][0]},
            [s for g in taken for s in work[g][1] if s in tests], priced, JOBS)
        began = time.monotonic()
        r = as_result(stage_preset(preset, select, rdl, False, only=tests, tag=preset))
        timing.append('%.0f s predicted, %.0f s taken' % (guess, time.monotonic() - began))
        if r.state == 'FAIL':
            r.note = '%d groups of round %d (%s): %s' % (len(taken), rounds,
                                                         ', '.join(taken[:6]), r.note)
            r.unreached = [preset + ':' + g for g in left]
            return r
        ledger = Ledger('test-' + preset)  # as the round left it, at its new binaries
        fps.update(dict(test_units(preset, select, set(names)) or []))
        if contract_round:
            # Only their contract tests ran: a group whose tests are all contracts and
            # passed is done; the others come back for their remaining tests.
            finished = [g for g in taken if all(n in contracts and ledger.done(n, fps.get(n))
                                                for n in groups[g])]
            done += finished
            left = [g for g in order if g in (set(rest) | set(taken)) - set(finished)]
            if r.state == 'left':
                break
            continue
        if r.state == 'left':  # stopped at its share: what did not pass is not reached
            cut = [g for g in taken if any(not ledger.done(n, fps.get(n)) for n in groups[g])]
            done += [g for g in taken if g not in cut]
            left = cut + left
            break
        done += taken
    note = '%d of %d groups tested in %d rounds in a %.0f s share%s%s' % (
        len(done), len(done) + len(left), rounds, mine,
        ' (%s)' % '; '.join(timing) if timing else '',
        '' if not left else '; not reached: %d (%s)' % (
            len(left), ', '.join(left[:6]) + (' and more' if len(left) > 6 else '')))
    return Result('ok' if rounds else 'clean', note,
                  unreached=[preset + ':' + g for g in left])


def share_deadline(name, dl):
    """The deadline of the stage NAME's share of the running last line, ending
    dependents.STOP seconds early; DL itself outside a tier's run or for a stage with no
    weight."""
    if name not in LAST_SHARES or name not in AHEAD:
        return dl
    return Deadline(max(0, min(share(name, dl), dl.left()) - dependents.STOP))


def under_share(name, fn):
    """The stage NAME's FN on its share of the last line (share_deadline). One its share
    stopped ('left') passes and names what it did not reach (its result's `unreached`,
    else the stage itself as not finished), rather than leaving the tier unfinished."""
    def stage(dl, dry):
        if dry:
            return fn(dl, dry)
        sdl, mine = share_deadline(name, dl), share(name, dl)
        r = as_result(fn(sdl, dry))
        if r.state == 'left' and sdl is not dl:
            r.state = 'ok'
            r.note = (r.note + '; ' if r.note else '') + 'stopped at its %.0f s share' % mine
            r.unreached = r.unreached or [name + ':not finished']
        return r
    return stage


def owners_by_root():
    """(owner, rank) over repository-relative directories: OWNER(d) is d's group
    (dependents.owner over linux-gcc's manifest), RANK(d) sorts nearest the dependency
    root first (the manifest's order; a directory no component holds after them, by
    name)."""
    try:
        with open(os.path.join(ROOT, 'build', 'linux-gcc', 'vtr-manifest.json')) as stream:
            manifest = json.load(stream)
    except (OSError, ValueError):
        manifest = []
    comps = [os.path.relpath(c['dir'], ROOT) for c in manifest]
    index = {d: i for i, d in enumerate(comps)}

    def owner(d):
        return dependents.owner(d, comps)

    def rank(d):
        g = owner(d)
        return (index.get(g, len(index)), g)
    return owner, rank


def not_reached(name, units, ledger, failed, group):
    """NAME:GROUP(key) of each of a pool's UNITS ((key, fp, arg)) that neither passed
    (in LEDGER) nor failed (FAILED keys), in the units' order, each group once."""
    out = []
    for key, fp, _ in units:
        if key in failed or ledger.done(key, fp):
            continue
        g = name + ':' + group(key)
        if g not in out:
            out.append(g)
    return out


def shared_pool(name, units, work, dl, ledger, log, group):
    """pool_run's result (as_result) with the units it did not reach as `unreached`."""
    counts = pool_run(units, work, dl, ledger, log)
    r = as_result((counts, log))
    if counts[2]:
        r.unreached = not_reached(name, units, ledger, counts[1], group)
    return r


STAGES = dict([
    ('format', stage_format),
    ('regenerate', regenerate),
    # Outer's deps runs the tool tests a change reaches; the last line's, every one.
    ('deps', always_stage('deps')),
    ('deps-full', always_stage('deps', '--full')),
    ('compliance', always_stage('compliance')),
    # The last line's stages after linux-gcc that are not presets run on their shares
    # (under_share; the presets' shares are stage_shared's).
    ('tidy', under_share('tidy', lambda dl, dry: stage_tidy(dl, dry))),
    ('tidy-changed', stage_tidy_changed),
    ('boot-netns', under_share('boot-netns', tree_stage('boot-netns', boot_fp))),
    ('release', under_share('release', tree_stage('release', tree_fingerprint))),
    ('packages', under_share('packages', tree_stage('packages', tree_fingerprint))),
    ('standalone', under_share('standalone', lambda dl, dry: stage_standalone(dl, dry))),
    ('fuzz', under_share('fuzz', lambda dl, dry: stage_fuzz(dl, dry))),
    ('interop-runner', under_share('interop-runner', lambda dl, dry: stage_preset(
        'linux-gcc', scope.selection(INTEROP_RUNNER), dl, dry, must_run=True))),
    ('linux-gcc-changed', stage_changed),
    ('linux-gcc-dependents', stage_dependents),
] + [(p, preset_stage(p)) for p, _ in PRESETS])

# The tiers (the owner, 2026-12-12). Each runs its stages in order, in priority, until its
# deadline. Outer runs one compiler, and of it the changed components' own tests (the
# owner, 2026-12-23: "the different libraries should be independently testable to a high
# degree that e2e integration tests across a half dozen compilers isn't needed to have high
# confidence in a change. running every compiler feels like something that belongs in the
# longest possible test runtime"). The last line holds the outer tier's stages with their
# whole-tree forms in place of the changed-only ones (linux-gcc for linux-gcc-changed, the
# full tidy, after the image presets whose trees its cross profiles read, for
# tidy-changed): what the outer tier passed at this tree is clean there and costs seconds.
# Their dependents fill what the budget leaves, last, so that tidy-changed is not starved
# (the lead, 2026-12-23).
OUTER = ['format', 'regenerate', 'deps', 'compliance', 'linux-gcc-changed', 'tidy-changed',
         'linux-gcc-dependents']
LAST_LINE = [
    'format', 'regenerate', 'deps-full', 'compliance', 'linux-gcc', 'linux-clang', 'linux-tsan',
    'linux-fma', 'kvm-x86_64', 'linux-asan', 'kvm-x86_64-1core', 'qemu-aarch64',
    'qemu-aarch64-kernel', 'qemu-cortex-m', 'qemu-riscv32', 'tidy', 'linux-aarch64',
    'boot-netns', 'fuzz', 'release', 'packages', 'standalone', 'interop-runner']
TIERS = {'outer': (OUTER, 1200), 'last-line': (LAST_LINE, 3600)}
assert set(LAST_LINE) | set(OUTER) == set(STAGES)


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
    rc, late = run_cmd(['ctest', '--preset', preset] + ctest_jobs() +
                       ['--tests-from-file', lst, '--stop-time', stop], log, dl.left() + 30)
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
    global RUN
    RUN = None  # status reads what completed runs recorded, and no run of its own
    args = scope.configure(sys.argv[1:])
    mode, name, budget, names = parse(args)
    scope.announce()
    if mode != 'status':
        held.stop_if_held(ROOT)  # a mutation run is changing the sources
    if mode == 'inner':
        if scope.CURRENT != 'full':
            sys.exit('--scope m5 is supported for outer, last-line, status and ctest')
        return inner(name.split(','), 300 if budget is None else budget)
    if mode == 'ctest':
        return run_ctest(name)
    tier = name
    limit = TIERS[tier][1]
    budget = limit if budget is None else budget
    stages = [(n, STAGES[n]) for n in names]
    if mode == 'status':
        for line in last_run_lines(tier):
            print(line)
        pending = 0
        for name, fn in stages:
            r = fn(Deadline(0), True)
            if r in (0, None):
                print('ci: [done] %s' % name)
            else:
                if r not in ('runs every time', FILLS):
                    pending += 1
                print('ci: [todo] %s: %s' % (name, r if isinstance(r, str) else '%d units' % r))
        print('ci: scope=%s: %s' % (scope.CURRENT,
                                    'every stage has passed at this tree' if not pending else
                                    '%d stages have work left' % pending))
        return 0 if not pending else 3
    RUN = '%s-%d-%s' % (time.strftime('%Y%m%d-%H%M%S'), os.getpid(), os.urandom(3).hex())
    start = time.monotonic()
    dl = Deadline(budget)
    failed, left, unreached = [], [], []
    reach_seconds = None  # what reaching outer's unreached is predicted to take
    for i, (name, fn) in enumerate(stages):
        AHEAD[:] = [n for n, _ in stages[i:]]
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
        unreached += r.unreached
        if r.unreached_seconds is not None:  # linux-gcc-dependents', the one that prices
            reach_seconds = r.unreached_seconds
    with open('/proc/loadavg') as f:
        load = ' '.join(f.read().split()[:3])
    secs = time.monotonic() - start
    over = record_run(tier, names, secs, limit, failed, left,
                      [u for u in unreached if ':' not in u])
    print('ci: %s (%.0f s of %d s, load %s)' % (
        verdict(failed, left, None if names == TIERS[tier][0] else names, limit, over,
                unreached, reach_seconds),
        secs, limit, load))
    return 1 if failed else 3 if left else 0


def record_run(tier, names, secs, limit, failed, left, unreached=()):
    """Writes the run into runs.json: completed (its entries count for later runs) only
    when no stage was left at the deadline and it took no longer than the tier's LIMIT (a
    --budget above it, as the GitHub jobs give on a cold runner, lets a run finish, not
    count), with the dependents it did not reach (UNREACHED, for `ci.sh sample
    --unreached`). Returns the seconds of every run of the tier since its last completed
    one, this one included, when this one was over budget."""
    data = load_runs()
    last = data.setdefault('last', {})
    prev = last.get(tier) or {}
    over = None
    if left or secs > limit:
        over = secs + (prev.get('over_since', 0) if prev.get('state') == 'over budget' else 0)
    else:
        done = data.setdefault('completed', [])
        done.append(RUN)
        del done[:-KEEP_RUNS]
    last[tier] = {'run': RUN, 'seconds': round(secs), 'budget': limit,
                  'state': 'over budget' if over is not None else 'failed' if failed
                           else 'passed',
                  'stages': names, 'failed': failed, 'left': left,
                  'unreached': list(unreached),
                  'over_since': round(over) if over is not None else 0}
    os.makedirs(os.path.dirname(runs_path()), exist_ok=True)
    tmp = runs_path() + '.tmp'
    with open(tmp, 'w') as f:
        json.dump(data, f, indent=0, sort_keys=True)
    os.replace(tmp, runs_path())
    return over


def last_run_lines(tier):
    """status: the tier's last run against its budget."""
    r = (load_runs().get('last') or {}).get(tier)
    if not r:
        return ['ci: no %s run recorded at this tree' % tier]
    line = 'ci: last %s run %s: %d s of its %d s budget, %s' % (
        tier, r['run'], r['seconds'], r['budget'], r['state'])
    if r['state'] == 'over budget':
        line += ('; %d s in the runs since the last completed one: the next run redoes their '
                 'work' % r['over_since'])
    if r.get('stages') != TIERS[tier][0]:
        line += ' (stages: %s)' % ', '.join(r.get('stages') or [])
    return [line]


# The command that runs, by their history, the tests of the dependents the last outer run
# did not reach (runs.json keeps them: record_run), for so many minutes.
SAMPLE_UNREACHED = 'tools/ci.sh sample %dm --preset linux-gcc --tests-only --unreached'
SAMPLE_MINUTES = 20  # at most, and when what reaching them takes is not known


def sample_minutes(seconds):
    """The length of a sample that reaches what is predicted to take SECONDS (None: not
    known), its stop margin included: whole minutes, at most SAMPLE_MINUTES."""
    if seconds is None:
        return SAMPLE_MINUTES
    return max(1, min(SAMPLE_MINUTES, int(-(-(seconds + dependents.STOP) // 60))))


def verdict(failed, left, selected=None, limit=None, over=None, unreached=(),
            unreached_seconds=None):
    """A tier's last line: the stages that failed and those left at the deadline, by name;
    or that every one passed (of a tier's, or only those --only SELECTED). A run left
    unfinished at its deadline is a failure of the tier, not work for a next run. Then
    what a stage filling the budget's remainder did not reach (UNREACHED), with the sample
    that reaches outer's, as long as UNREACHED_SECONDS (predicted) asks."""
    said = []
    if failed:
        said.append('%d stages failed: %s' % (len(failed), ', '.join(failed)))
    if left:
        said.append('the tier FAILED: over its %s budget with %d stages not finished: %s; '
                    'a later run redoes their work' % (
                        '%d s' % limit if limit else '', len(left), ', '.join(left)))
        if over is not None and limit and over > limit + 1:
            said[-1] += ' (%d s in over-budget runs since the last completed one)' % over
    elif over is not None:
        # Finished under a --budget above the tier's, and past the tier's own.
        said.append('over the tier\'s %d s budget (%d s since the last completed run): a '
                    'later run redoes this one\'s work' % (limit, over))

    def listed(groups):
        return ', '.join(groups[:8]) + (
            ' and %d more' % (len(groups) - 8) if len(groups) > 8 else '')
    outer = [u for u in unreached if ':' not in u]  # linux-gcc-dependents'
    if outer:
        said.append('not reached in the budget, for the last line: %d dependents (%s); '
                    'a sample reaches them: %s' % (
                        len(outer), listed(outer),
                        SAMPLE_UNREACHED % sample_minutes(unreached_seconds)))
    shares = {}  # the last line's: PRESET:GROUP, from stage_shared
    for u in unreached:
        if ':' in u:
            p, g = u.split(':', 1)
            shares.setdefault(p, []).append(g)
    if shares:
        said.append('not reached in their shares: ' + '; '.join(
            '%s %d (%s)' % (p, len(gs), listed(gs)) for p, gs in shares.items()))
    if failed or left:
        return '; '.join(said)
    if selected is not None:
        return '; '.join(['every stage selected has passed at this tree: ' +
                          ', '.join(selected)] + said)
    return '; '.join(['every stage has passed at this tree'] + said)


if __name__ == '__main__':
    sys.exit(main())
