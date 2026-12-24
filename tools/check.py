#!/usr/bin/env python3
"""Build, test and lint with short, predictable output (for people and agents).

  tools/check.py build [-p PRESET] [-k] [--lib COMPONENT[,..]] [TARGET[,TARGET...] ...]
                                                     build (configures the preset if needed)
  tools/check.py build [-p PRESET] --all             the whole tree
  tools/check.py build [-p PRESET] --at REV --out DIR TARGET...   a past revision's binaries
  tools/check.py test  [-p PRESET[,PRESET]] [--timeout S] TEST[,TEST...] [FILTER]
  tools/check.py test  [-p PRESET] [--like WORD] [--component-set A,B] [--skip-missing]
                       [TEST,...]                    build what the tests need, run them
  tools/check.py test  --show REGEX TEST[,TEST...]   its matching output lines, passing or not
  tools/check.py test  --repeat N[--load K] [--before DIR] TEST[,TEST...]   flaky or not
  tools/check.py test  --plan [-p PRESET] TEST[,TEST...]   the build steps each needs now
  tools/check.py lint  [--fix] [--all] [--changed [REV]] [FILE ...]
                                                     clang-format + clang-tidy on changed files,
                                                     check-spec on the mutation specs they touch,
                                                     tools/lint/py_lint.py on changed .py files
  tools/check.py gate  [--no-fix] [--only STEP[,STEP]] [--standalone] [--slowest N]
                       [-k] COMPONENT[,COMPONENT...] all new-library gates for each component
                                                     (lint, deps and the link probe once)
  tools/check.py gate  --changed                     for an open batch: the gates of what the
                                                     branch changed, as far as it reaches
  tools/check.py precheck COMPONENT[,COMPONENT...]   before a gate: the checks without a test
  tools/check.py list  [SUBSTR]                      components, tests, test cases, headers
  tools/check.py list  --tests NAME|DIR|REGEX [-p PRESET]      test names for `test`
  tools/check.py includers HEADER[,..] [-p PRESET[,..]]        what a header change reaches,
  tools/check.py affected-tests HEADER[,..] [-p ..] [--names]  without a build
  tools/check.py build --includers HEADER[,..] -k    compile only the units that include it

Every step prints one status line, `[ok]` or `[FAIL]`. A failure adds a short excerpt (the
first distinct compiler errors, failed checks, or the tail of the output) and the path of
the full log under build/logs/. A build's line says what ninja did (`N steps` or `up to
date`), and fails when a dry run still finds a compile or link of a named target out of
date. The exit status is 0 only if every step passed; it is 2 when nothing was built or run
(a refusal, wrong usage) and 1 for a failure. The output is already short: don't filter it
through grep or tail (a filter once hid a failure).

TEST is a ctest name (`check.py list` finds them), exact; several are separated by commas.
FILTER is a substring of test-case names (not a glob or regex) for in-tree harness
binaries (`netstack_test "zero window"`, one TEST only); it runs the binary directly.
`--like WORD` adds every test of the preset whose name holds WORD (any case), and
`--component-set A,B` every test those components add (their CMake files, read by
tools/cmake_tests.py), only those the preset registers; neither takes FILTER. With
either, or `--skip-missing`, a TEST the preset does not register is left out with a
`[skip]` line (after one configure) instead of failing the run. `build --lib A,B` builds
those components' libraries (`vtr_<name>`, what `probe.py --link` reads). `lint --changed`
lints what the branch changed since main's merge base (or REV's), as `--base main`; its
changed `.py` files must compile and import nothing unused, and the lines added to them
are at most 100 characters. `test --plan` prints, per TEST, the build steps `ninja -n`
finds for its targets (a whole tree for a test with none), and the total for them all,
and builds and runs nothing: a name that would rebuild half the tree shows first. A
harness run in which no test case ran fails, and so does a test that was skipped.

A whole tree is built only when asked for: `build` without a target needs `--all`, and
`test` refuses one of over 600 steps for a test with no `build-target:` label unless
`--full` is given; a build of over 300 steps is said before it starts.
`test -p A,B` (or `-p no-os`, the five presets without an operating system) prints a line
per preset, all output for one that fails, and leaves out with a `[skip]` line the tests a
preset does not register; a TEST that none registers fails.
`test --show REGEX` prints the matching lines of each test's output after its status line. A
test that a signal ended says which one, and whether the kernel killed for memory meanwhile;
every test's log ends with its peak resident size (`--show 'peak resident'`), which is never
under ctest's own, about 16 MB. A TEST that only other presets register fails and names them.
The logs of failed tests, configures and builds are kept, the last five of each test and
preset (build/logs/*.failed-TIME*.log).
`test --repeat N` prints one line per test: how many of N runs passed, their least, median
and greatest time, and the load; `--load K` keeps K processors busy meanwhile. Every failed
run's log is kept. `--before DIR` runs the test's command in turn with the files in DIR and
with this tree's.
`build --at REV --out DIR` makes those files: it builds TARGETs from REV's sources with
REV's own CMake files in a temporary worktree, removed at the end however the run ends (one
killed outright leaves it to the next run), and copies them to DIR with the logs. When REV
is too old it says so and leaves nothing: it lacks the preset (its presets are listed), or
its configure or build fails with this machine's tools (the first errors are shown). A
binary that opens a source file by its compiled-in path does not find it afterwards.
`includers` and `affected-tests` read the sources' #includes and build.ninja (tools/reach.py).
An `[INCOMPLETE]` line (on stderr) says what they cannot know, and their count is then "at
least": a preset that does not compile some of the sources, or is not configured, a generated
header not written yet, a test that names no target.

`build -k` keeps going and lists every distinct compiler error (after a move or rename). `gate`
formats the changed files first (`--no-fix` only checks them): re-read a file it reformatted before
editing it. It then runs `ci.sh deps`, before any build. A `[run]` line says when each step
starts. The gate stops when lint or deps fails and at the first configure or build that
fails, and its last lines then name the steps that did NOT RUN; `-k` (`--keep-going`) runs
every step whatever fails. A failed test or release check stops nothing. It ends with the
build and test time of each preset and its slowest steps. Its
standalone step builds and tests the component alone, and is skipped when no file of the component,
no CMake file of a component it requires, nothing under cmake/ and no tool its build runs changed
since main's merge base; `--standalone` runs it anyway. The QUIC interop runner's cases run on
linux-gcc only, when the QUIC path changed. `gate --changed` finds the components itself and also
leaves out the tests and the link probe where the changed files cannot reach them, each named with
its reason (tools/gate_reach.py): it is for a batch that is still open, a finished item needs
`gate NAME`. `precheck` runs what a gate fails late or often on and no test. `--only STEP[,STEP]`
runs only those of lint, deps, tests, release, standalone and probe (naming standalone runs it
whatever changed), to rerun what failed; its last line names the steps that ran, never "all steps
passed". A gate of several components ends with a line per component, naming the steps it failed
(`tests linux-clang`, `release`, `standalone`). The default preset is linux-gcc.
"""
import argparse
import contextlib
import difflib
import glob
import io
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
LOGS = os.path.join(ROOT, 'build', 'logs')
SOURCE_DIRS = ('libraries/', 'hal/', 'platforms/', 'tools/', 'examples/', 'tests/')
TIDY_DIRS = ('libraries/', 'hal/')
# Source prefixes compiled only by another preset, and that preset (for clang-tidy).
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tidy_profiles import TIDY_CROSS, TIDY_MACHINE, absent_here  # noqa: E402

ERROR_RX = re.compile(r'(\berror:|undefined reference|undefined symbol|^CMake Error)')
NOISE_RX = re.compile(r'(required from|In instantiation of|In file included from|'
                      r'In (member )?function|In constructor|In destructor|At global scope|'
                      r'^\s+\d+ \| |^\s+\| |^ninja: build stopped|^\[\d+/\d+\]|^FAILED: |'
                      r'^\s*/usr/bin/)')
CTEST_NOISE_RX = re.compile(r'(^\d+% tests passed|^Total Test time|^The following tests|'
                            r'^\s+\d+ - \S+ \(|^Errors while running CTest|^Test project|'
                            r'^\s*Start\s+\d+:|^\s*\d+/\d+ Test\s+#|'
                            r'^check\.py: peak resident size)')


def rel(line):
    return line.replace(ROOT + '/', '')


def log_path(name):
    os.makedirs(LOGS, exist_ok=True)
    return os.path.join(LOGS, re.sub(r'[^A-Za-z0-9_.-]+', '_', name) + '.log')


# Failed runs' logs keep_failed keeps per test, and per preset for its configures and its
# builds: a mutation run fails its oracle once per killed mutant, so the oldest copies
# beyond these go.
KEEP_FAILED = 5


def keep_failed(log, now=None, most=KEEP_FAILED, target=''):
    """A copy of a failed run's `log` beside it, named for when it ran
    (NAME.failed-YYYYMMDD-HHMMSS.log, a counter added when that exists, then a build's
    `target`), so the next run, which rewrites `log`, cannot lose a failure that does not
    repeat (a flaky test's, a build that the next edit changes); the oldest copies beyond
    `most` are removed. The copy's path."""
    stamp = time.strftime('%Y%m%d-%H%M%S', time.localtime(now))
    base = log[:-len('.log')] if log.endswith('.log') else log
    end = ('.' + re.sub(r'[^A-Za-z0-9_+-]+', '_', target) if target else '') + '.log'
    kept = '%s.failed-%s%s' % (base, stamp, end)
    n = 1
    while os.path.exists(kept):
        n += 1
        kept = '%s.failed-%s-%02d%s' % (base, stamp, n, end)
    shutil.copyfile(log, kept)
    copies = []
    for path in glob.glob(glob.escape(base) + '.failed-*.log'):
        m = re.search(r'\.failed-(\d{8}-\d{6})(?:-(\d+))?(?:\.[\w+-]+)?\.log$', path)
        if m:
            copies.append(((m.group(1), int(m.group(2) or 1)), path))
    for _, old in sorted(copies)[:-most]:
        os.remove(old)
    return kept


def run(cmd, log, timeout=None, env=None, cwd=None, contained=False, memory=False):
    """Runs cmd (in ROOT unless `cwd`) with output to `log`; returns (status, output,
    seconds). A run with a time limit (every run of tests has one), or `contained`, leaves
    no process of its own behind on Linux: past the limit subprocess.run ends only the
    ctest it started, and the test ran on. With `memory` the output ends with
    memory_use.lines: such a run's peak resident size, and kills for memory during it."""
    start = time.monotonic()
    kills = memory_use.oom_kills() if memory else None
    p = None
    contained = (contained or timeout is not None) and sys.platform == 'linux'
    start_and_wait = contain.run if contained else subprocess.run
    with open(log, 'w') as f:
        f.write('$ ' + ' '.join(cmd) + '\n')
        f.flush()
        try:
            p = start_and_wait(cmd, cwd=cwd or ROOT, stdout=f, stderr=subprocess.STDOUT,
                               timeout=timeout, env=env)
            status = p.returncode
        except subprocess.TimeoutExpired:
            f.write('\ncheck.py: timed out after %s s\n' % timeout)
            status = 124
        if memory:
            f.seek(0, os.SEEK_END)  # after what the command wrote through its own copy
            f.write(''.join('%s\n' % line for line in memory_use.lines(
                getattr(p, 'peak', None), kills, memory_use.oom_kills())))
    with open(log, errors='replace') as f:
        out = f.read()
    return status, out, time.monotonic() - start


def report(ok, what, secs, log, excerpt=()):
    print('[%s] %s (%.1f s)' % ('ok' if ok else 'FAIL', what, secs))
    if not ok:
        for line in excerpt:
            print('    ' + line)
        print('    log: ' + os.path.relpath(log, ROOT))


def compiler_errors(out, limit=6):
    """The first `limit` distinct error lines, each with one line of useful context."""
    lines = out.splitlines()
    seen, picked = set(), []
    for i, line in enumerate(lines):
        if not ERROR_RX.search(line):
            continue
        key = re.sub(r'^\S+:\d+:\d+: ', '', line).strip()
        if key in seen:
            continue
        seen.add(key)
        picked.append(rel(line)[:300])
        for nxt in lines[i + 1:i + 4]:
            if not NOISE_RX.search(nxt) and not ERROR_RX.search(nxt) and nxt.strip():
                picked.append('  ' + rel(nxt.strip())[:200])
                break
        if len(seen) >= limit:
            picked.append('(more errors may follow; see the log)')
            break
    return picked or [rel(l)[:300] for l in lines[-15:]]


def configured_here(preset):
    """True when build/<preset> was configured from this checkout. A build tree copied
    from another checkout (a copy-on-write worktree) names that checkout as its source and
    must be configured again."""
    cache = os.path.join(ROOT, 'build', preset, 'CMakeCache.txt')
    if not os.path.exists(os.path.join(ROOT, 'build', preset, 'build.ninja')) or \
            not os.path.exists(cache):
        return False
    home = toolchain = None
    with open(cache, errors='replace') as f:
        for line in f:
            if line.startswith('CMAKE_HOME_DIRECTORY:'):
                home = line.split('=', 1)[1].strip()
            elif line.startswith('CMAKE_TOOLCHAIN_FILE:'):
                toolchain = line.split('=', 1)[1].strip()
    if home is None or os.path.realpath(home) != os.path.realpath(ROOT):
        return False
    # CMake reads a toolchain file's flags once, into the cache: a toolchain file changed
    # since (a pull or merge that adds a -D) is never seen until the cache is rebuilt.
    if toolchain and os.path.exists(toolchain) and \
            os.path.getmtime(toolchain) > os.path.getmtime(cache):
        return False
    return True


def drop_foreign_cache(build_dir, source_dir):
    """Removes build_dir's CMakeCache.txt when another checkout's source configured it (a
    copy-on-write worktree copies build/ with absolute paths): cmake refuses to reuse it."""
    cache = os.path.join(build_dir, 'CMakeCache.txt')
    if not os.path.exists(cache):
        return
    with open(cache, errors='replace') as f:
        for line in f:
            if line.startswith('CMAKE_HOME_DIRECTORY:'):
                if os.path.realpath(line.split('=', 1)[1].strip()) != os.path.realpath(source_dir):
                    os.remove(cache)
                return


def ensure_configured(preset):
    if configured_here(preset):
        return True
    print('[note] build/%s is not configured from this checkout: configuring it; what is asked '
          'of it is then built from nothing' % preset, flush=True)
    cache = os.path.join(ROOT, 'build', preset, 'CMakeCache.txt')
    if os.path.exists(cache):
        os.remove(cache)  # another checkout's cache: cmake refuses to reuse it
    return configure(preset)


def configure(preset):
    """Runs CMake for the preset and reports it; a failure's log is kept. True when it
    passed."""
    log = log_path(preset + '-configure')
    st, out, secs = run(['cmake', '--preset', preset], log)
    report(st == 0, 'configure ' + preset, secs, keep_failed(log) if st else log,
           compiler_errors(out))
    return st == 0


def gcc_cross_tidy_args(preset):
    """clang-tidy arguments for a preset compiled by a cross GCC (qemu-cortex-m, decision
    0038; qemu-riscv32, decision 0041): clang does not find that GCC's own freestanding
    libstdc++ and newlib headers, so they are passed as GCC reports its search list.
    Empty for any other preset."""
    cache = os.path.join(ROOT, 'build', preset, 'CMakeCache.txt')
    if not os.path.exists(cache):
        return []
    text = open(cache).read()
    m = re.search(r'^VTR_ARM_NONE_EABI:\w+=(.*)$', text, re.M)
    if m:
        gxx = [os.path.join(m.group(1), 'bin', 'arm-none-eabi-g++'), '-mcpu=cortex-m33', '-mthumb']
    else:
        m = re.search(r'^VTR_RISCV_NONE_ELF:\w+=(.*)$', text, re.M)
        if not m:
            return []
        gxx = [os.path.join(m.group(1), 'bin', 'riscv-none-elf-g++'), '-march=rv32imac',
               '-mabi=ilp32']
    p = subprocess.run(gxx + ['-E', '-x', 'c++', '-v', os.devnull], capture_output=True, text=True)
    dirs = p.stderr.split('#include <...> search starts here:', 1)[-1].split(
        'End of search list.', 1)[0].split()
    # Clang takes its target from an arm-none-eabi driver's name, not riscv-none-elf's.
    target = ([] if 'arm-none-eabi' in gxx[0]
              else ['--extra-arg-before=--target=riscv32-unknown-elf'])
    return target + ['--extra-arg=-nostdinc++'] + ['--extra-arg=-isystem' + d for d in dirs]


def build(preset, targets, keep_going=False):
    if not ensure_configured(preset):
        return False
    cmd = ['cmake', '--build', '--preset', preset]
    for t in targets:
        cmd += ['--target', t]
    if keep_going:
        cmd += ['--', '-k', '0']
    log = log_path(preset + '-build')
    st, out, secs = run(cmd, log)
    if st != 0 and "rebuilding 'build.ninja': subcommand failed" in out:
        # ninja's regeneration keeps the old cache, so a cache variable a preset gained
        # since this tree was configured never reaches it: configure from the preset.
        cst, cout, _ = run(['cmake', '--preset', preset], log_path(preset + '-configure'))
        if cst == 0:
            st, out, secs = run(cmd, log)
    objects = [t for t in targets if t.endswith(('.o', '.obj'))]  # `--includers`: hundreds
    named = [t for t in targets if t not in objects] + (
        ['%d objects' % len(objects)] if objects else [])
    what = 'build %s%s' % (preset, (' ' + ' '.join(named)) if named else '')
    if st != 0:
        report(False, what, secs, keep_failed(log, target='+'.join(named)[:60]),
               compiler_errors(out, limit=40 if keep_going else 6))
        return False
    what += ' (%s)' % ran_steps(out)
    # A fast [ok] is believable only if nothing it names is left out of date: ccache hits
    # make a real rebuild take 0.2 s, and once a worker took such a line for a stale image
    # (2026-12-14). A dry run after the build lists any compile or link it left undone.
    stale = stale_steps(preset, targets)
    report(not stale, what if not stale else what + ': still out of date after the build',
           secs, log, stale[:6])
    return not stale


STEP_RX = re.compile(r'^\[(\d+)/(\d+)\] (.*)$', re.M)
# Steps that make an object, a library or a program: a dry run that still lists one after
# a build means the build did not do what it was asked. A POST_BUILD command (the `.efi`
# and ESP of a UEFI image, an objcopy) runs in its target's link step, so this covers it.
REAL_STEP_RX = re.compile(r'^(Building \S+ object|Linking \S+ (executable|static library|'
                          r'shared library|shared module)) ')
# A custom command (`add_custom_command(OUTPUT ...)`) is dirty for a reason of its own when
# `ninja -d explain` says its output is missing, older than an input, or built by another
# command line; one dirty only because an `add_custom_target` it depends on always runs
# is explained only as "is dirty", which is not counted (that target's symbolic outputs
# under CMakeFiles/ never exist, and are left out).
EXPLAIN_RX = re.compile(r"^ninja explain: (?:output (\S+) doesn't exist|"
                        r"(?:(?:restat of )?output |recorded mtime of )"
                        r"(\S+) older than most recent input (\S+)|command line changed for "
                        r"(\S+))", re.M)
_NINJA_PATH = re.compile(r'(?:\$.|[^\s$|:])+')


def custom_outputs(build_ninja):
    """The explicit file outputs of the custom-command edges of a build.ninja's text, less
    CMake's symbolic `CMakeFiles/<target>` outputs."""
    out = set()
    for m in re.finditer(r'^build (.*?)(?<!\$): CUSTOM_COMMAND\b', build_ninja, re.M):
        explicit = m.group(1).split(' | ')[0]
        for path in _NINJA_PATH.findall(explicit):
            path = re.sub(r'\$(.)', r'\1', path)
            if 'CMakeFiles/' not in path:
                out.add(path)
    return out


def stale_custom(explain, outputs):
    """['custom command still out of date: OUTPUT (why)'] of the custom outputs `explain`
    (ninja -d explain's lines) gives a reason of their own."""
    found = []
    for m in EXPLAIN_RX.finditer(explain):
        missing, older, newer, changed = m.groups()
        path = missing or older or changed
        if path not in outputs:
            continue
        why = ('missing' if missing else 'command line changed' if changed else
               'older than ' + newer)
        line = 'custom command still out of date: %s (%s)' % (path, why)
        if line not in found:
            found.append(line)
    return found


def ran_steps(out):
    """What ninja did, in words: 'N steps' or 'up to date'."""
    steps = STEP_RX.findall(out)
    if not steps:
        return 'up to date'
    return '%d step%s' % (len(steps), '' if len(steps) == 1 else 's')


def stale_steps(preset, targets, build_dir=None):
    """The compile, link and custom-command steps ninja would still run for `targets` (the
    default target when none) after a build: `ninja -n -d explain`, which changes nothing.
    Empty when up to date. `build_dir` (default build/<preset>) is for the tests."""
    build_dir = build_dir or os.path.join(ROOT, 'build', preset)
    cmd = ['ninja', '-C', build_dir, '-n', '-d', 'explain'] + list(targets)
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if p.returncode != 0:
        last = (p.stdout + p.stderr).strip().splitlines() or ['exit %d' % p.returncode]
        return ['ninja -n failed: ' + last[-1][:200]]
    stale = ['ninja would still run: ' + s[2] for s in STEP_RX.findall(p.stdout)
             if REAL_STEP_RX.match(s[2])]
    if 'ninja explain:' in p.stdout + p.stderr:
        try:
            with open(os.path.join(build_dir, 'build.ninja'), errors='replace') as f:
                outputs = custom_outputs(f.read())
        except OSError:
            outputs = set()
        stale += stale_custom(p.stdout + p.stderr, outputs)
    return stale


def ctest_info(preset, name):
    """(command list, properties dict) of ctest test `name`, or None."""
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return None
    for t in json.loads(p.stdout).get('tests', []):
        if t['name'] == name:
            props = {pr['name']: pr['value'] for pr in t.get('properties', [])}
            command = t.get('command') or \
                ctest_file_command(os.path.join(ROOT, 'build', preset), name)
            return command, props
    return None


_CTEST_ADD = re.compile(r'^add_test\((?:\[=\[(.*?)\]=\]|"([^"]*)") "([^"]*)"', re.M)


def ctest_file_commands(build_dir):
    """{test: [executable]} as the CTestTestfile.cmake files under `build_dir` give them.
    ctest's JSON leaves out the command of a test whose executable does not exist yet (a
    fresh tree); the file names it, so the target is known before it is built (a
    hand-written add_test with no build-target label, as the web app's)."""
    found = {}
    for d, _, files in os.walk(build_dir):
        if 'CTestTestfile.cmake' in files:
            with open(os.path.join(d, 'CTestTestfile.cmake'), errors='replace') as f:
                for m in _CTEST_ADD.finditer(f.read()):
                    found.setdefault(m.group(1) or m.group(2), [m.group(3)])
    return found


def ctest_file_command(build_dir, name):
    """[executable] of test `name` from ctest_file_commands, or []."""
    return ctest_file_commands(build_dir).get(name, [])


def test_names(preset):
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return []
    return [t['name'] for t in json.loads(p.stdout).get('tests', [])]


def without_number(line):
    """A line of a test's output without the test's number, which `ctest -V` puts first."""
    return re.sub(r'^\d+: ', '', line)


# `test --show`: what each line it prints begins with, and how many it prints of one test.
SHOWN = '    | '
SHOW_MOST = 40


def show_lines(rx, out, log):
    """Prints the lines of a run's output (without its first, the command) that match `rx`,
    after its status line."""
    hits = [l for l in map(without_number, out.splitlines()[1:]) if rx.search(l)]
    for line in hits[:SHOW_MOST]:
        print(SHOWN + line[:300])
    if len(hits) > SHOW_MOST or not hits:
        print(SHOWN + '(%s; log: %s)' % (
            '%d more lines match' % (len(hits) - SHOW_MOST) if hits else
            'no line matches %r' % rx.pattern, os.path.relpath(log, ROOT)))


def test_excerpt(out):
    """Failed checks (with their values), failed cases, sanitizer reports with a few stack
    frames, test-script failures; otherwise the tail of the output."""
    lines = [l for l in out.splitlines() if not CTEST_NOISE_RX.search(l)]
    bare = [without_number(l) for l in lines]
    keep = []
    i = 0
    while i < len(lines) and len(keep) < 30:
        l = lines[i]
        if 'check failed' in l:
            keep.append(l)
            if i + 1 < len(lines) and bare[i + 1].lstrip().startswith('values:'):
                keep.append(lines[i + 1])
                i += 1
        elif ('ERROR: AddressSanitizer' in l or 'WARNING: ThreadSanitizer' in l
              or 'ERROR: LeakSanitizer' in l):
            keep.append(l)
            keep += [lines[j] for j in range(i + 1, min(i + 12, len(lines)))
                     if re.match(r'\s+#\d', bare[j])][:6]
        elif (bare[i].startswith(('FAILED:', 'M1 FAILED')) or 'panic' in l
              or 'runtime error:' in l or 'qemu_run:' in l or 'Timeout' in l):
            keep.append(l)
        i += 1
    more = sum('check failed' in l for l in lines[i:])
    if more:
        keep.append('(%d more failed checks; see the log)' % more)
    summary = summary_line(out)
    if keep:
        return [rel(l)[:300] for l in keep + ([summary] if summary else [])]
    return [rel(l)[:300] for l in [l for l in lines if l.strip()][-15:]]


def summary_line(out):
    """The most specific summary: the harness's own line, then a script's, then ctest's."""
    lines = out.splitlines()
    for rx in (r'\d+ test\(s\), \d+ failed', r'replayed \d+|M1 \S+ ok', r'tests passed'):
        for line in reversed(lines):
            if re.search(rx, line):
                return without_number(line.strip())
    return ''


def library_target(name):
    """The CMake target of component `name`'s library: vtr_<name>, `-` as `_`
    (cmake/vtr.cmake's vtr_target_name)."""
    return 'vtr_' + name.replace('-', '_')


def cmd_build(args):
    # Targets as `check.py test` takes tests: separated by commas, by spaces, or both.
    targets = [t for arg in args.targets for t in arg.split(',') if t]
    # --lib COMPONENT[,...]: its library's target, without looking it up in build.ninja
    # (a review had to, to link a probe against it).
    for name in [n for n in (getattr(args, 'lib', None) or '').split(',') if n]:
        cdir = component_dir(name)
        if cdir is None:
            print('[FAIL] --lib: no component %r (find names with: tools/check.py list %s)'
                  % (name, name))
            return 1
        if not os.path.isdir(os.path.join(ROOT, cdir, 'src')):
            print('[skip] --lib %s: header-only (no src/), nothing to build' % name)
            continue
        targets.append(library_target(name))
    if getattr(args, 'lib', None) and not targets:
        return 0
    if getattr(args, 'includers', None):
        objects = reach.includer_objects(sys.modules[__name__], args.preset, args.includers)
        if objects is None:
            return DID_NOT_RUN
        targets += objects
        if not targets:
            return 0
    if getattr(args, 'at', None) or getattr(args, 'out', None):
        return build_revision(args, targets)
    if not targets and not getattr(args, 'all', False):
        n = (planned_steps(os.path.join(ROOT, 'build', args.preset), None)
             if configured_here(args.preset) else 'it is not configured here yet')
        refuse('build -p %s names no target, so it would build the whole tree (%s). Name the '
               'targets, or build it all'
               % (args.preset, '%d steps' % n if isinstance(n, int) else n), '--all')
        return DID_NOT_RUN
    return 0 if build(args.preset, targets, args.keep_going) else 1


def build_revision(args, targets):
    """`build --at REV --out DIR TARGET...` (tools/build_at.py)."""
    if not (args.at and args.out and targets) or getattr(args, 'all', False):
        print('[FAIL] --at REV goes with --out DIR and at least one TARGET')
        return DID_NOT_RUN
    import build_at  # Linux only (fcntl), as nothing else here is
    start = time.monotonic()
    what = 'build %s %s at %s' % (args.preset, ' '.join(targets), args.at)
    try:
        files = build_at.build(sys.modules[__name__], args.at, args.preset, targets, args.out,
                               ROOT)
    except build_at.Failed as e:
        print('[FAIL] %s: %s' % (what, e.why))
        for line in e.excerpt:
            print('    ' + line)
        if e.log:
            print('    log: ' + e.log)
        return 1
    print('[ok] %s: %s (%.1f s)' % (what, ' '.join(files), time.monotonic() - start))
    return 0


def find_test(preset, name):
    """ctest_info of `name`, configuring again once if it is not known (a test added since
    the last configure); prints similar names and returns None when it does not exist."""
    info = ctest_info(preset, name)
    if info is None:
        info = ctest_info(preset, name) if configure(preset) else None
    if info is None:
        names = test_names(preset)
        close = difflib.get_close_matches(name, names, n=5, cutoff=0.5) or \
            [n for n in names if name in n][:5]
        print('[FAIL] no ctest test named %r in %s%s' % (
            name, preset, ('; similar: ' + ', '.join(close)) if close else
            ' (find names with: tools/check.py list SUBSTR)'))
        elsewhere = preset_names() if name not in preset_names() else []
        elsewhere = [p for p in elsewhere if p != preset and name in listed_tests(p)]
        if elsewhere:
            print('    %s is a test of %s: tools/check.py test -p %s %s' % (
                name, ', '.join(elsewhere), elsewhere[0], name))
        elif name in preset_names():
            print('    %s is a preset: several go after -p with commas, -p %s,%s' % (
                name, preset, name))
    return info


def preset_names():
    """The names of the configure presets a build can use."""
    with open(os.path.join(ROOT, 'CMakePresets.json'), encoding='utf-8') as f:
        return [p['name'] for p in json.load(f)['configurePresets']
                if not p.get('hidden') and p['name'] != 'base']


def listed_tests(preset):
    """The preset's ctest names as its CMake files read, configured or not (0.3 s); none
    when they cannot be read."""
    try:
        return cmake_tests.test_names(preset, ROOT)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError):
        return []


def filter_mistake(preset, name, text):
    """What FILTER `text` of the test `name` was meant to be, when it is itself a test: a
    line, or None."""
    if text not in test_names(preset):
        return None
    return '%s is a test, not a part of a case name: several tests go with commas, %s,%s' % (
        text, name, text)


BUILD_NOTHING = 'build-nothing'  # cmake/README.md, "Test labels"


def test_build_targets(command, props, build_dir):
    """Explicit build-target:<name> labels let script tests declare prerequisites.

    Legacy QEMU/netns scripts keep their whole-tree fallback. A Python integration
    test whose only generated input is an app can opt in without building unrelated
    components. Native harness binaries still infer their own target as before. A test
    labelled `build-nothing` (a compile-only check, a script reading only sources) needs
    no target: an empty set.
    """
    targets = set()
    labels = props.get('LABELS', [])
    if isinstance(labels, str):
        labels = labels.split(';')
    if BUILD_NOTHING in labels:
        return set()
    for label in labels:
        if label.startswith('build-target:'):
            name = label[len('build-target:'):]
            if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_.+-]*', name):
                raise ValueError('invalid build-target label: ' + label)
            targets.add(name)
    exe = command[0] if command else ''
    if os.path.basename(exe).startswith('qemu-'):
        # CMake put a cross preset's emulator before the test's program (linux-aarch64).
        exe = next((a for a in command[1:] if a.startswith(build_dir + os.sep)), '')
    if exe.startswith(build_dir + os.sep) and not exe.endswith('.py'):
        targets.add(os.path.basename(exe))
    return targets or None


def component_test_names(preset, cdir, known):
    """The names of `known` (the preset's ctest names) that the component in `cdir` adds:
    those whose CMake files lie in its directory (tools/cmake_tests.py's reading). None
    when the CMake files cannot be read."""
    try:
        dirs = cmake_tests.test_dirs(preset, ROOT)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
        print('[FAIL] --component-set: tools/cmake_tests.py cannot read %s: %s'
              % (preset, str(e)[:160]))
        return None
    return [n for n in known if n in dirs and (dirs[n] == cdir or
                                              dirs[n].startswith(cdir + '/'))]


def selected_tests(args, preset, several=False):
    """(test names, whether a name missing on the preset is skipped) from TEST, --like
    WORD (every test name holding WORD, as `check.py list WORD` shows them) and
    --component-set A,B (every test of those components), in that order, each once; None
    after printing why when the selection fails. `several`: other presets are tested too, so
    one without any of the tests is no failure."""
    names = [n for n in (args.test or '').split(',') if n]
    like = getattr(args, 'like', None)
    comps = [c for c in (getattr(args, 'component_set', None) or '').split(',') if c]
    skip = getattr(args, 'skip_missing', False)
    if like or comps:
        if args.filter is not None:
            print('[FAIL] FILTER applies to one TEST, not to --like or --component-set')
            return None
        known = test_names(preset)
        if like:
            hits = [n for n in known if like.lower() in n.lower()]
            if not hits and not several:
                print('[FAIL] --like %s: no test of %s holds it' % (like, preset))
                return None
            names += hits
        for c in comps:
            cdir = component_dir(c)
            if cdir is None:
                print('[FAIL] --component-set: no component %r (tools/check.py list %s)'
                      % (c, c))
                return None
            own = component_test_names(preset, cdir, known)
            if own is None:
                return None
            if not own:
                print('[skip] --component-set: %s has no test on %s' % (c, preset))
            names += own
        # Names a list reads from the preset exist there; one given by hand may not.
        skip = True
    names = list(dict.fromkeys(names))
    if like or comps:
        print('test: %d test(s) selected: %s' % (len(names), ', '.join(names[:12]) +
                                                 (' ...' if len(names) > 12 else '')))
    if not names and not (several and (like or comps)):
        print('[FAIL] no test to run: give TEST, --like WORD or --component-set A,B')
        return None
    return names, skip


def skip_missing(preset, names):
    """`names` without those the preset does not register, configuring once first if any
    is missing (a test added since the last configure); prints the ones left out."""
    known = set(test_names(preset))
    if all(n in known for n in names):
        return names
    configure(preset)
    known = set(test_names(preset))
    missing = [n for n in names if n not in known]
    if missing:
        print('[skip] not tests of %s: %s' % (preset, ', '.join(missing)))
    return [n for n in names if n in known]


# The steps above which `check.py test` says how much it builds, and above which it does not
# build a whole tree nobody asked for. Both are plan/tools.md B1's numbers: a no-OS tree is
# 230 to 320 steps, which is minutes, and linux-gcc's over 2,000, which took up to 31.
WARN_STEPS = 300
REFUSE_STEPS = 600
# The status of a command that neither built nor ran anything: argparse's for wrong usage. A
# failed build or test is 1, so a caller (mutate.py) can tell them apart.
DID_NOT_RUN = 2


def refuse(why, option):
    """Prints why nothing was done, and this command with OPTION, which does it."""
    print('[REFUSED] %s:\n    %s' % (why, shlex.join(
        ['tools/check.py', sys.argv[1], option] + sys.argv[2:])))


def refreshed(preset):
    """Regenerates build/<preset>'s ninja files if a CMake file changed: until then ninja and
    ctest know only the old targets, tests and labels, so nothing is chosen from them before.
    False when CMake fails, which it says."""
    st, _, _ = run(['cmake', '--build', '--preset', preset, '--target', 'build.ninja'],
                   log_path(preset + '-refresh'))
    # From the preset, for a cache variable that it gained (as `build` does).
    return st == 0 or configure(preset)


def manifest_is_old(preset):
    """Whether a CMake file changed since build/<preset> was configured (or ninja cannot
    tell)."""
    return planned_steps(os.path.join(ROOT, 'build', preset), {'build.ninja'}) != 0


def may_build(preset, per_test, fresh, full):
    """Whether `test` goes on to build what PER_TEST ({test: targets, None for the whole
    tree}) needs; says how much that is when it is much, or the tree is FRESH."""
    whole = [name for name, targets in per_test.items() if targets is None]
    n = planned_steps(os.path.join(ROOT, 'build', preset),
                      None if whole else set().union(*per_test.values()))
    if isinstance(n, str) or (n <= WARN_STEPS and not fresh):
        return True  # what stops ninja is the build's to report
    names = '%s%s' % (', '.join(whole[:6]), ' ...' if len(whole) > 6 else '')
    if whole and n > REFUSE_STEPS and not full:
        refuse('%d test(s) name no build target (cmake/README.md, "ctest labels"), so the '
               'whole %s tree would be built, %d steps: %s. Label them, or build it all'
               % (len(whole), preset, n, names), '--full')
        return False
    print('[note] %s: %d build steps first%s' % (
        preset, n, ', the whole tree, for ' + names if whole else ''), flush=True)
    return True


# The presets with no operating system under the program (`-p no-os`).
NO_OS = ('kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-cortex-m',
         'qemu-riscv32')


def cmd_test(args):
    presets = []
    for name in args.preset.split(','):
        presets += NO_OS if name == 'no-os' else [name] if name else []
    presets = list(dict.fromkeys(presets))
    for option in ('load', 'before'):
        if getattr(args, option, None) and not getattr(args, 'repeat', None):
            print('[FAIL] --%s goes with --repeat N' % option)
            return DID_NOT_RUN
    if getattr(args, 'show', None) is not None:
        if getattr(args, 'repeat', None):
            print('[FAIL] --show prints one run\'s lines: it does not go with --repeat')
            return DID_NOT_RUN
        try:
            args.show = re.compile(args.show)
        except re.error as e:
            print('[FAIL] --show %r is no regular expression: %s' % (args.show, e))
            return DID_NOT_RUN
    if len(presets) == 1:
        return test_preset(args, presets[0])
    if not presets:
        print('[FAIL] -p names no preset')
        return DID_NOT_RUN
    if getattr(args, 'before', None):
        print("[FAIL] --before holds one preset's binaries; give one preset")
        return DID_NOT_RUN
    return test_presets(args, presets)


def test_presets(args, presets):
    """`test -p A,B`: one line per preset, with all its output when it fails. A preset is
    asked only for the tests it registers; a TEST that none registers fails."""
    statuses, found = [], set()
    for preset in presets:
        start = time.monotonic()
        if not ensure_configured(preset):
            statuses.append(1)
            continue
        text, ran = io.StringIO(), []
        with contextlib.redirect_stdout(text):
            status = test_preset(args, preset, ran)
        found.update(ran)
        lines = text.getvalue().splitlines()
        # With --show a passing test's own line stays too: it says whose lines follow it.
        if status == 0 and not getattr(args, 'plan', False) and not getattr(args, 'show', None):
            lines = [l for l in lines if l.startswith(('[skip]', '[note]', '[ok] repeat'))]
        for line in lines:
            print(line)
        if ran and status != DID_NOT_RUN:
            print('[%s] %s: %d test(s) (%.1f s)' % ('FAIL' if status else 'ok', preset,
                                                    len(ran), time.monotonic() - start),
                  flush=True)
        statuses.append(status)
    missing = [n for n in dict.fromkeys((args.test or '').split(',')) if n and n not in found]
    if not any(statuses) and (missing or not found):
        print('[FAIL] on none of %s: %s' % (', '.join(presets), ', '.join(missing) or
                                            'any test asked for'))
        return 1
    return 1 if 1 in statuses else max(statuses)


def test_preset(args, preset, several=None):
    """Builds what the tests need and runs them on one preset; the exit status. `several`,
    a list, when other presets are tested too: it gets the tests this one registers."""
    fresh = not configured_here(preset)
    # Before the tests are chosen: an old list lacks those a merge added, and the targets
    # that the others need since.
    if not ensure_configured(preset) or not (fresh or refreshed(preset)):
        return 1
    picked = selected_tests(args, preset, several is not None)
    if picked is None:
        return 1
    names, skip = picked
    if several is not None:
        known = set(test_names(preset))
        absent = [n for n in names if n not in known]
        names = [n for n in names if n in known]
        several += names
        if absent or not names:
            print('[skip] not tests of %s: %s' % (preset, ', '.join(absent) or 'all'))
        if not names:
            return 0
    elif skip:
        names = skip_missing(preset, names)
        if not names:
            print('[FAIL] none of the tests exist on %s' % preset)
            return 1
    if args.filter is not None and len(names) != 1:
        print('[FAIL] FILTER applies to one test binary; give one TEST with it')
        return 1
    infos = []
    for n in names:
        info = find_test(preset, n)
        if info is None:
            return 1
        infos.append((n, info))
    build_dir = os.path.join(ROOT, 'build', preset)
    per_test = {}
    for name, (command, props) in infos:
        try:
            per_test[name] = test_build_targets(command, props, build_dir)
        except ValueError as e:
            print('[FAIL] ' + str(e))
            return 1
    whole_tree = any(t is None for t in per_test.values())
    targets = set().union(*(t for t in per_test.values() if t is not None))
    if getattr(args, 'plan', False):
        return print_plan(build_dir, per_test)
    if whole_tree or targets:
        if not may_build(preset, per_test, fresh, getattr(args, 'full', False)):
            return DID_NOT_RUN
        if not build(preset, [] if whole_tree else sorted(targets)):
            return 1
    status = 0
    run_test = repeat_one_test if getattr(args, 'repeat', None) else run_one_test
    for name, (command, props) in infos:
        status |= run_test(args, preset, build_dir, name, command, props)
    return status


def planned_steps(build_dir, targets):
    """The number of steps `ninja -n` would run for `targets` (the whole tree when None),
    or an error line. A dry run: nothing is built. An empty set (`build-nothing`) is 0."""
    if targets is not None and not targets:
        return 0
    cmd = ['ninja', '-C', build_dir, '-n'] + sorted(targets or [])
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if p.returncode:
        tail = (p.stdout + p.stderr).strip().splitlines() or ['exit %d' % p.returncode]
        return 'ninja -n failed: ' + tail[-1][:200]
    return len(STEP_RX.findall(p.stdout))


def print_plan(build_dir, per_test):
    """`test --plan`: per test, the build steps its targets need now, and for them all
    together (steps tests share count once), from `ninja -n`; nothing is built or run (12g
    h2 pool self-review: one name added 1,556 steps). 1 when a dry run fails."""
    status = 0
    for name, targets in per_test.items():
        n = planned_steps(build_dir, targets)
        what = 'the whole tree' if targets is None else ', '.join(sorted(targets)) or 'nothing'
        if isinstance(n, str):
            print('[FAIL] plan %s: %s' % (name, n))
            status = 1
            continue
        print('plan %s: %d step%s (%s)' % (name, n, '' if n == 1 else 's', what))
    if len(per_test) > 1 and not status:
        whole = any(t is None for t in per_test.values())
        n = planned_steps(build_dir, None if whole else
                          set().union(*per_test.values()))
        print('plan: %d step%s for all %d tests' % (n, '' if n == 1 else 's', len(per_test)))
    return status


def test_command(args, preset, build_dir, name, command, props):
    """(command, environment or None, seconds it may take) of a run of ctest test NAME; None
    after saying that FILTER does not apply to it."""
    exe = command[0] if command else ''
    is_binary = exe.startswith(build_dir + os.sep) and not exe.endswith('.py')
    timeout = args.timeout or float(props.get('TIMEOUT', 600)) * 2
    if args.filter is None:
        # -V: the harness's own summary reaches the log even when the test passes, so
        # cases skipped inside a passing binary are seen. (ctest's --timeout cannot raise a
        # TIMEOUT property, which every vtr_test sets: --timeout here only shortens a run.)
        return ['ctest', '--preset', preset, '-R', '^%s$' % re.escape(name), '-V'], None, timeout
    if not is_binary:
        print('[FAIL] %s is not a test binary; FILTER only applies to harness tests' % name)
        meant = filter_mistake(preset, name, args.filter)
        if meant:
            print('    ' + meant)
        return None
    return [exe, args.filter], test_environment(props), timeout


def test_environment(props):
    """The environment with the test's ENVIRONMENT property, for a run without ctest; None
    when it has none."""
    pairs = props.get('ENVIRONMENT')
    return dict(os.environ, **dict(kv.partition('=')[::2] for kv in pairs)) if pairs else None


def outcome(st, out, direct, skip_status=77):
    """'ok', 'fail' or 'skip' of a test's run. ctest's exit status counts a skipped test, or
    a binary with some cases skipped, as passed: it is not. `direct`: the test ran without
    ctest, so its own status can say that it was skipped."""
    if st == 0 and re.search(r'\*\*\*Skipped|\btests? skipped|, \d+ skipped$|^SKIPPED: ', out,
                             re.M):
        return 'skip'
    if st == skip_status and direct:
        return 'skip'
    return 'ok' if st == 0 else 'fail'


# ctest's line for a test that one of these signals ended: `1/1 Test #7: x ....Subprocess
# killed***Exception: 3.0 sec`. The test's own output has `7: ` before it under -V.
ENDED_RX = re.compile(r'^ *\d+/\d+ Test +#\d+: .*Subprocess (killed|terminated)\*\*\*Exception',
                      re.M)


def ended_by(st, out):
    """'SIGKILL' or 'SIGTERM' when that signal ended the test (or the ctest over it), None
    otherwise. Neither says that a check failed: they come from outside the test, or from the
    kernel when memory runs out. The time limits are told apart: ctest says `***Timeout`, and
    this tool's own limit gives status 124."""
    m = ENDED_RX.search(out)
    if m:
        return 'SIGKILL' if m.group(1) == 'killed' else 'SIGTERM'
    return {137: 'SIGKILL', -9: 'SIGKILL', 143: 'SIGTERM', -15: 'SIGTERM'}.get(st)


# The signals a program's own fault ends it with, by the status of a run without ctest (in
# Linux's numbers: not every system's Python has these names).
OWN_FAULT = {128 + 4: 'SIGILL', 128 + 5: 'SIGTRAP', 128 + 6: 'SIGABRT', 128 + 7: 'SIGBUS',
             128 + 8: 'SIGFPE', 128 + 11: 'SIGSEGV'}


def ended_notes(st, out, direct):
    """What a failed test's report says first: the signal that ended it, if one did, a kill
    for memory during the run, and then its peak resident size. `direct`: it ran without
    ctest, so its status is the program's own."""
    outside = ended_by(st, out)
    # tools/mutate/oracle.py reads the first line, and takes the test for no verdict; the
    # second is a failure of the test's own.
    said = ['check.py: the test was ended by %s, not by a failed check' % outside] \
        if outside else []
    if not outside:
        crash = OWN_FAULT.get(st) if direct else next(filter(None, (
            ctest_out.signal_of(why) for _, why in ctest_out.failed_tests(out))), None)
        said = ['check.py: the test crashed: %s' % crash] if crash else []
    return said + memory_use.notes(out, bool(said))


# A script's `SKIP: why`, the harness's `skipped: why` and `SKIPPED: case`, ctest's lines.
SKIP_RX = re.compile(r'\bskip(?:ped)?\b', re.I)


def run_one_test(args, preset, build_dir, name, command, props):
    planned = test_command(args, preset, build_dir, name, command, props)
    if planned is None:
        return 1
    cmd, env, timeout = planned
    log = log_path('%s-test-%s' % (preset, name))
    st, out, secs = run(cmd, log, timeout=timeout, env=env, memory=True)
    what = 'test %s %s%s' % (preset, name,
                             (' "%s"' % args.filter) if args.filter is not None else '')
    got = outcome(st, out, args.filter is not None)
    report_test(args, preset, name, what, got, st, out, secs, log)
    if getattr(args, 'show', None):
        show_lines(args.show, out, log)
    return int(got != 'ok')


def report_test(args, preset, name, what, got, st, out, secs, log):
    """run_one_test's status line, with why the test did not pass (`got`: outcome's word)."""
    if got == 'ok':
        s = summary_line(out)
        report(True, what + (': ' + s if s else ''), secs, log)
    elif got == 'fail':
        notes = ended_notes(st, out, args.filter is not None)
        if args.filter is not None and 'no test case ran' in out:
            notes += filter(None, [filter_mistake(preset, name, args.filter)])
        report(False, what, secs, keep_failed(log), notes + test_excerpt(out))
    elif st == 0:
        report(False, what + ': SKIPPED (whole or in part), not passed', secs, log,
               [l.strip() for l in out.splitlines() if SKIP_RX.search(l)][:5])
    else:
        report(False, what + ': every matching case was SKIPPED', secs, log, test_excerpt(out))


def repeat_one_test(args, preset, build_dir, name, command, props):
    """`test --repeat N`: run_one_test's run N times, one line for all of them
    (tools/repeat_test.py). With --before DIR both sides run the test's command without
    ctest, once with DIR's files and once with the build tree's."""
    planned = test_command(args, preset, build_dir, name, command, props)
    if planned is None:
        return 1
    cmd, env, timeout = planned
    commands, cwd, skip_status, direct = [('', cmd)], None, 77, args.filter is not None
    if args.before:
        only = repeat_test.ctest_only(props)
        try:
            if only:
                raise ValueError('ctest judges it by %s, and --before runs it without' % only)
            now = cmd if direct else command
            commands = [('before', repeat_test.before_command(now, build_dir, args.before)),
                        ('now', now)]
        except ValueError as e:
            print('[FAIL] --before: %s: %s' % (name, e))
            return 1
        env, cwd, direct = test_environment(props), props.get('WORKING_DIRECTORY'), True
        skip_status = int(props.get('SKIP_RETURN_CODE') or 77)

    def side(label, cmd):
        log = log_path('%s-test-%s%s' % (preset, name, '-' + label if label else ''))

        def once():
            st, out, secs = run(cmd, log, timeout=timeout, env=env, cwd=cwd, memory=True)
            return outcome(st, out, direct, skip_status), secs, log, \
                ended_notes(st, out, direct) + test_excerpt(out)
        return label, once
    status = 0
    for label, ok, text, failed in repeat_test.repeat(
            [side(*c) for c in commands], args.repeat, args.load or 0,
            lambda log: os.path.relpath(keep_failed(log, most=max(args.repeat, KEEP_FAILED)),
                                        ROOT)):
        print('[%s] repeat %s %s%s: %s' % ('ok' if ok else 'FAIL', preset, name,
                                          ' (%s)' % label if label else '', text))
        for line in failed:
            print('    ' + line)
        status |= not ok
    return int(status)


def changed_files(base=None):
    """Files changed against HEAD (and untracked ones), and also those committed since `base`
    when given (CI: the commit before a push, or a pull request's base; a gate on a branch:
    main)."""
    def git(*a):
        return subprocess.run(['git'] + list(a), cwd=ROOT, capture_output=True,
                              text=True).stdout.split()
    files = set(git('diff', '--name-only', 'HEAD')) | set(
        git('ls-files', '--others', '--exclude-standard'))
    if base:
        files |= set(git('diff', '--name-only', base + '...HEAD'))
    return sorted(f for f in files if os.path.exists(os.path.join(ROOT, f)))


def all_sources():
    out = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=ROOT, capture_output=True,
                         text=True).stdout.split()
    return out


COMPONENT_SUBDIRS = ('include', 'src', 'tests', 'fuzz', 'benchmarks', 'examples')


def component_root(path):
    """The component directory a file belongs to: `libraries/net/quic/` for
    `libraries/net/quic/include/vtr/quic/frame.hpp`, `hal/linux/uring/` for a uring file.
    (Taking the first two segments gave the area, `libraries/net/`, and a header change
    re-tidied every library in it.)"""
    parts = path.split('/')
    for i, p in enumerate(parts):
        if p in COMPONENT_SUBDIRS and i > 0:
            return '/'.join(parts[:i]) + '/'
    return '/'.join(parts[:-1]) + '/'


def tidy_groups(units):
    """{preset: sources}: whose compile database clang-tidy reads each of `units` with.
    Sources that compile only for another architecture (they hold its inline assembly) are
    checked against that architecture's."""
    groups = {}
    profiles = TIDY_CROSS | TIDY_MACHINE
    for u in units:
        preset = next((p for pre, p in profiles.items() if u.startswith(pre)), 'linux-clang')
        groups.setdefault(preset, []).append(u)
    return groups


def tidy_units(files):
    """The .cpp files to run clang-tidy on: changed ones, plus every .cpp of a component
    whose header changed (headers are checked through the files that include them)."""
    units = set()
    for f in files:
        if not f.startswith(TIDY_DIRS):
            continue
        if f.endswith('.cpp'):
            units.add(f)
        elif f.endswith('.hpp'):
            lib = component_root(f)
            units.update(s for s in all_sources() if s.startswith(lib) and s.endswith('.cpp'))
    return sorted(units)


def run_parallel(cmd, units, log, per_call=4):
    """Runs cmd + a few of `units` at a time, VTR_TIDY_JOBS (default: the core count)
    calls at once; the outputs go to `log` in the order of `units`. Returns what run()
    does."""
    from concurrent.futures import ThreadPoolExecutor
    jobs = int(os.environ.get('VTR_TIDY_JOBS') or os.cpu_count() or 1)
    chunks = [units[i:i + per_call] for i in range(0, len(units), per_call)]
    start = time.monotonic()

    def one(chunk):
        p = subprocess.run(cmd + chunk, cwd=ROOT, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, errors='replace')
        return p.returncode, p.stdout

    with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        results = list(pool.map(one, chunks))
    out = ''.join(o for _, o in results)
    with open(log, 'w') as f:
        f.write('$ ' + ' '.join(cmd) + ' <%d files, %d at a time>\n' % (len(units), jobs))
        f.write(out)
    status = max((s for s, _ in results), default=0)
    return status, out, time.monotonic() - start


def lint_source(files):
    """The source checks (tools/lint/source_lint.py): the size rule, history in comments,
    public API comments, header bodies, stranded comments, names and outputs, each held
    against its ratchet. True when they pass."""
    start = time.monotonic()
    fails = source_lint.run(files)
    secs = time.monotonic() - start
    if not fails:
        print('[ok] source checks (%d files, %.1f s)' % (len(files), secs))
        return True
    print('[FAIL] source checks: %d in %d files (%.1f s)' % (
        len(fails), len({f[0] for f in fails}), secs))
    source_lint.report(fails, 15)
    return False


def touched_specs(files):
    """The tracked mutation specs that `files` concern: a spec among them, and one with an
    entry whose `file` is among them (its `from` may no longer be found there)."""
    return spec_tools.touched_specs(files, ROOT)


def check_touched_specs(files):
    """`mutate.py --check-spec` on touched_specs(files), so a mutation whose quoted code a
    change moved fails here, before a mutation run (a moved `from` line once surfaced only
    at the run). True when there is none or every one is valid."""
    specs = touched_specs(files)
    if not specs:
        return True
    log = log_path('lint-specs')
    st, out, secs = run([sys.executable, 'tools/mutate.py', '--check-spec'] + specs, log)
    lines = [l for l in out.splitlines()[1:] if l.strip()]
    report(st == 0, 'mutation specs (%d touched)' % len(specs), secs, log, lines[:15])
    return st == 0


def lint_python(files, base=None):
    """tools/lint/py_lint.py on the `.py` files among the changed ones: each compiles and
    imports nothing unused, and the lines added since `base`'s merge base (or HEAD) are at
    most 100 characters. True when there is none or every one passes."""
    files = [f for f in files if os.path.isfile(os.path.join(ROOT, f))]
    if not files:
        return True
    start = time.monotonic()
    since = 'HEAD'
    if base:
        mb = subprocess.run(['git', 'merge-base', base, 'HEAD'], cwd=ROOT, capture_output=True,
                            text=True).stdout.strip()
        since = mb or base
    found = py_lint.check(files, since, ROOT)
    secs = time.monotonic() - start
    lines = ['%s:%d: %s' % p for p in found]
    log = log_path('lint-python')
    with open(log, 'w') as f:
        f.write(''.join(line + '\n' for line in lines))
    report(not found, 'python checks (%d files)' % len(files), secs, log,
           lines[:15] + (['(%d more)' % (len(lines) - 15)] if len(lines) > 15 else []))
    return not found


def refill_hints(files):
    """`tools/lint/rewrap.py FILE LINE` for each line of the C++ `files` (relative to ROOT)
    over the limit in a `//` comment paragraph that a rewrap shortens."""
    out = []
    for f in files:
        with open(os.path.join(ROOT, f), encoding='utf-8', errors='replace') as fh:
            text = fh.read()
        out += ['overlong comment: tools/lint/rewrap.py %s %d' % (f, n)
                for n in sorted(rewrap.refillable(f, text, rewrap.limit_of(f)))]
    return out


def read_bytes(path):
    """The bytes of `path` (relative to ROOT), the file closed."""
    with open(os.path.join(ROOT, path), 'rb') as f:
        return f.read()


def refill_comments(files):
    """Refills, in place, each `//` comment paragraph of the C++ `files` (relative to ROOT)
    with a line over the limit that a rewrap shortens, as `tools/lint/rewrap.py --fix`
    does: clang-format would break such a line unevenly. The files it rewrote."""
    out = []
    for f in files:
        path = os.path.join(ROOT, f)
        with open(path, encoding='utf-8') as fh:
            text = fh.read()
        width = rewrap.limit_of(f)
        targets = [p.start for p in rewrap.overlong(f, text, width)]
        if not targets:
            continue
        new, _ = rewrap.rewrap(f, text, targets, width)
        with open(path, 'w', encoding='utf-8') as fh:
            fh.write(new)
        out.append(f)
    return out


def cmd_lint(args):
    # --changed [REV]: what this branch changed since its merge base with REV (main), as
    # --base does, without naming the files.
    base = args.base or getattr(args, 'changed', None)
    picked = args.files or (all_sources() if args.all else changed_files(base))
    files = [f for f in picked if f.endswith(('.cpp', '.hpp')) and f.startswith(SOURCE_DIRS)]
    checked = [f for f in picked if source_lint.lintable(f)]
    specs_ok = check_touched_specs(picked)
    specs_ok &= lint_python([f for f in picked if f.endswith('.py')], base)
    if not files:
        if checked and not lint_source(checked):
            return 1
        if not specs_ok:
            return 1
        print('[ok] lint: no changed C++ sources')
        return 0
    ok = specs_ok
    log = log_path('lint-format')
    if args.fix:
        before = {f: read_bytes(f) for f in files}
        refilled = refill_comments(files)
        if refilled:
            print('    refilled long comments (tools/lint/rewrap.py): ' +
                  ', '.join(refilled[:12]) + (' ...' if len(refilled) > 12 else ''))
        st, out, secs = run(['clang-format-20', '-i'] + files, log)
        changed = [f for f in files if read_bytes(f) != before[f]]
        report(st == 0, 'format --fix (%d files, %d reformatted)' % (len(files), len(changed)),
               secs, log, out.splitlines()[-10:])
        if changed:
            print('    reformatted (Read again before editing): ' + ', '.join(changed[:12]) +
                  (' ...' if len(changed) > 12 else ''))
    else:
        st, out, secs = run(['clang-format-20', '--dry-run', '--Werror'] + files, log)
        bad = sorted({m.group(1) for m in re.finditer(r'^(\S+):\d+:\d+: error', out, re.M)})
        excerpt = ['needs formatting: ' + os.path.relpath(b, ROOT) for b in bad[:20]]
        if bad:
            hints = refill_hints(files)
            excerpt += hints[:10] + (['(%d more)' % (len(hints) - 10)] if len(hints) > 10
                                     else [])
            excerpt.append('fix with: tools/check.py lint --fix' + (
                ' (it refills those comments with rewrap before clang-format)' if hints
                else ''))
        report(st == 0, 'format (%d files)' % len(files), secs, log, excerpt)
    ok &= st == 0
    ok &= lint_source(checked)
    if getattr(args, 'format_only', False):
        return 0 if ok else 1

    for preset, units in sorted(tidy_groups(tidy_units(files)).items()):
        if absent_here(preset):
            print('[skip] tidy %s (%d translation units): its headers are not on this machine' %
                  (preset, len(units)))
            continue
        if not ensure_configured(preset):
            return 1
        # clang-tidy needs only the compile database, current with the CMake files: no
        # module scanning (cmake/vtr.cmake), so no module map to build first. Regenerating
        # build.ninja reruns CMake when a CMake file changed, and builds nothing else.
        if not build(preset, ['build.ninja']):
            return 1
        log = log_path('lint-tidy' if preset == 'linux-clang' else 'lint-tidy-' + preset)
        st, out, secs = run_parallel(['clang-tidy-20', '-p', 'build/' + preset, '--quiet'] +
                                     gcc_cross_tidy_args(preset), units, log)
        warn = re.compile(r'^(\S+:\d+:\d+): (warning|error): (.*)$')
        hits, seen = [], set()
        for line in out.splitlines():
            m = warn.match(line)
            if m and m.group(0) not in seen:
                seen.add(m.group(0))
                hits.append(os.path.relpath(m.group(1), ROOT) + ': ' + m.group(3))
        failed = st != 0 or bool(hits)
        excerpt = hits[:15] + (['(%d more)' % (len(hits) - 15)] if len(hits) > 15 else [])
        report(not failed, 'tidy %s(%d translation units)' % (
            '' if preset == 'linux-clang' else preset + ' ', len(units)), secs, log,
               excerpt or out.splitlines()[-10:])
        ok &= not failed
    return 0 if ok else 1


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import registry  # noqa: E402  cmake/registry.json
import cmake_tests  # noqa: E402  test names without a configure
if __name__ == '__main__':  # gate.py imports `check`: that is this module, not a copy
    sys.modules['check'] = sys.modules['__main__']
import gate  # noqa: E402  `gate` and `precheck`
import reach  # noqa: E402  what a header change reaches
import ctest_out  # noqa: E402  the tests that ctest lists as failed, and why
import memory_use  # noqa: E402  a run's peak resident size, kills for memory
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lint'))
import source_lint  # noqa: E402  the source checks, size rule included (tools/lint/)
import py_lint  # noqa: E402  the Python checks (tools/lint/)
import repeat_test  # noqa: E402  `test --repeat`
import rewrap  # noqa: E402  the comment refill lint names (tools/lint/)
from mutate import contain  # noqa: E402  a run that leaves no process behind (tools/mutate/)
from mutate import spec as spec_tools  # noqa: E402  mutation specs (the package tools/mutate/)

LIBRARY_AREAS = registry.AREAS  # decisions 0024, 0031, 0033
HAL_BACKENDS = registry.HAL_BACKENDS  # decision 0025: hal/<backend>/<name>, or hal/<name>
# Directories whose components are libraries (gated, built standalone).
COMPONENT_TOPS = tuple('libraries/' + a for a in LIBRARY_AREAS) + tuple(
    'hal/' + b for b in HAL_BACKENDS) + ('hal',)


def component_dir(name, root=ROOT):
    for top in COMPONENT_TOPS + ('platforms', 'examples'):
        if os.path.isfile(os.path.join(root, top, name, 'CMakeLists.txt')):
            return top + '/' + name
    return None


def gate_binary(command, props, prefix):
    """The binary a gate builds for a test, without its extension, or None when the
    command names nothing under `prefix` (the component's build directory). A library,
    object file or device tree the command reads (a link probe's archive, a footprint
    gate's object, the tree QEMU boots another component's image with) is not a target:
    such a test's binary is its first build-target label's, in `prefix`."""
    named = [a for a in command if a.startswith(prefix)]
    built = [a for a in named if not a.endswith(('.a', '.o', '.obj', '.dtb'))]
    if built:
        return os.path.splitext(built[0])[0]
    if not named:
        return None
    declared = declared_targets(props)
    return os.path.join(prefix, declared[0]) if declared else None


def test_labels(props):
    labels = props.get('LABELS', [])
    return labels.split(';') if isinstance(labels, str) else labels


def declared_targets(props):
    """The targets a test's build-target:<name> labels declare, in their order."""
    return [lb[len('build-target:'):] for lb in test_labels(props)
            if lb.startswith('build-target:')]


def component_tests(preset, name, build_first=True, without=None, left_out=None):
    """ctest tests whose binary is built in the component's directory, [(name, binary,
    declared)] with `declared` the targets its build-target labels name (a script test of
    another component that runs this one's binary needs its own as well), and whether
    every one of them is built. A QEMU test runs a script; its image (an
    argument) is the binary, without the extension. ctest names a test's binary only once
    it exists, so in a freshly configured build directory the component's directory is
    built first (the test then shows only its working directory). Tests with the label
    `without` are not among them: their names go to the list `left_out`."""
    left_out = [] if left_out is None else left_out
    left_out.clear()
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return [], False
    prefix = os.path.join(ROOT, 'build', preset, 'vtr', name) + os.sep
    found, unbuilt = [], False
    for t in json.loads(p.stdout).get('tests', []):
        if t.get('command'):
            props = {q['name']: q.get('value') for q in t.get('properties', [])}
            binary = gate_binary(t['command'], props, prefix)
            if binary and without in test_labels(props):
                left_out.append(t['name'])
            elif binary:
                found.append((t['name'], binary, declared_targets(props)))
            continue
        wd = next((q['value'] for q in t.get('properties', [])
                   if q.get('name') == 'WORKING_DIRECTORY'), '')
        if (wd + os.sep).startswith(prefix):
            unbuilt = True
    if not build_first:
        return found, True
    if not found and not unbuilt:
        # A component added since this tree was configured: configure, then look again.
        if not configure(preset):
            return found, False
        unbuilt = True
    if unbuilt:
        # A failed build here is a failed gate: the tests it did not build would otherwise
        # drop out of the run unseen, and the gate end with "all steps passed" under a
        # [FAIL] build line (a gate was reported doing so on linux-clang and linux-asan,
        # 2026-12-12).
        if not build(preset, ['vtr/%s/all' % name]):
            return found, False
        return component_tests(preset, name, build_first=False, without=without,
                               left_out=left_out)
    return found, True


def hosted_components():
    """The components no freestanding image links: the registry's hosted and native lists,
    and the Windows backends (its windows list also names portable ones)."""
    portable = registry.components('portable')
    return [c for kind in ('hosted', 'native', 'windows') for c in registry.components(kind)
            if c not in portable]


NAMESPACE_RX = re.compile(r'^namespace (vtr(?:::\w+)*)', re.M)


def test_cases(path):
    """(line, name) of every TEST_CASE in `path`; a name clang-format wrapped onto several
    string literals is joined, as the compiler joins it."""
    return cmake_tests.case_names(open(os.path.join(ROOT, path), errors='replace').read())


def components():
    """(name, directory, include directories under include/vtr/, namespace) of every
    component: the target is vtr::<name>; the include path and namespace often differ."""
    out = []
    for top in COMPONENT_TOPS + ('platforms', 'examples'):
        base = os.path.join(ROOT, top)
        if not os.path.isdir(base):
            continue
        for name in sorted(os.listdir(base)):
            d = os.path.join(base, name)
            if not os.path.isfile(os.path.join(d, 'CMakeLists.txt')):
                continue
            inc = os.path.join(d, 'include', 'vtr')
            incs = sorted(os.listdir(inc)) if os.path.isdir(inc) else []
            spaces = {}
            for dirpath, _, files in os.walk(os.path.join(d, 'include')):
                for f in files:
                    if f.endswith('.hpp'):
                        for ns in NAMESPACE_RX.findall(open(os.path.join(dirpath, f),
                                                            errors='replace').read()):
                            spaces[ns] = spaces.get(ns, 0) + 1
            ns = max(spaces, key=spaces.get) if spaces else '-'
            out.append((name, top + '/' + name, incs, ns))
    return out


def list_test_names(preset):
    """(names, note) of the preset's ctest tests, without configuring: ctest's own list when
    build/<preset> was configured from this checkout and no CMake file changed since, else
    the CMake files read by tools/cmake_tests.py (a fresh worktree waited minutes for a
    configure here; review 2026-12-11-navigability, finding 3). `note` says where the names
    came from, or None."""
    here = configured_here(preset)
    if here and not manifest_is_old(preset):
        return test_names(preset), None
    try:
        return cmake_tests.test_names(preset, ROOT), (
            'test names read from the CMake files: ' + (
                'one changed since build/%s was configured' if here else
                'build/%s is not configured here') % preset)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
        return [], ('test names need a configure here (tools/cmake_tests.py: %s); run '
                    'cmake --preset %s' % (str(e)[:160], preset))


def test_marks(preset):
    """{test: '  (builds ...)'} of the preset's tests that build more than a program: an
    image, or, naming no target, the whole tree. Empty when it is not configured here."""
    build_dir = os.path.join(ROOT, 'build', preset)
    if not configured_here(preset):
        return {}
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    marks = {}
    for t in json.loads(p.stdout).get('tests', []) if p.returncode == 0 else []:
        props = {q['name']: q.get('value') for q in t.get('properties', [])}
        command = t.get('command', [])
        # Without a command the executable is not built yet: a program (ctest_file_command).
        if command and test_build_targets(command, props, build_dir) is None:
            marks[t['name']] = '  (builds the whole tree: it names no target)'
        elif any(a.startswith(build_dir) and a.endswith(('.img', '.efi', '.elf'))
                 for a in command):
            marks[t['name']] = '  (builds an image)'
    return marks


def exact_match(kind, name, text):
    """--exact: whether `text` (a component, test, header path or case name) is `name`'s
    own, not one that merely contains it (`sd` is not gpsdo's or mdns_sd's):
      comp    the component's name is `name`
      test    the test is `name` or starts with `name_` (sd_test, sd_fuzz_replay), a `-` of
              `name` being a `_` there (async_io_stream_test)
      header  a directory of its path is `name` (include/vtr/sd/...) or its stem is
      case    the case name starts with `name:` (the `sd: ...` convention)"""
    if kind == 'comp':
        return text == name
    if kind == 'test':
        name, text = name.replace('-', '_'), text.replace('-', '_')
        return text == name or text.startswith(name + '_')
    if kind == 'header':
        parts = text.split('/')
        return name in parts[:-1] or os.path.splitext(parts[-1])[0] == name
    return text.startswith(name + ':')


def dirs_of_tests(preset):
    """cmake_tests.test_dirs, or {} when it cannot read the CMake files."""
    try:
        return cmake_tests.test_dirs(preset, ROOT)
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError):
        return {}


def below(path, cdir):
    return path == cdir or path.startswith(cdir + '/')


def presets_with(found):
    """`; on PRESET: A, B` for each preset with a test name for which `found(name, the
    directory that adds it)` holds, as the CMake files say. One hosted preset stands for
    the others, which have the same tests or fewer (3 s in all)."""
    out = []
    for p in ('linux-gcc', *gate.OTHER_PRESETS):
        names = [n for n, d in dirs_of_tests(p).items() if found(n, d)]
        if names:
            out.append('; on %s: %s' % (p, ', '.join(names[:3]) +
                                        (', ...' if len(names) > 3 else '')))
    return ''.join(out)


def cmd_list_tests(what, preset):
    """`list --tests`: on one line, separated by commas, the preset's tests of the component
    `what`, or added in the directory `what` or below it, or whose name the regular
    expression `what` finds. What else there is to say goes to stderr."""
    path = os.path.relpath(os.path.abspath(what), ROOT)
    cdir = component_dir(what) or (path if os.path.isdir(os.path.join(ROOT, path)) else None)
    if cdir:
        def found(name, directory):
            return below(directory, cdir)
    else:
        try:
            rx = re.compile(what)
        except re.error as e:
            print('list: --tests %r is no component, directory or regular expression: %s'
                  % (what, e), file=sys.stderr)
            return 2

        def found(name, directory):
            return rx.search(name)
    names, note = list_test_names(preset)
    if note:
        print('(%s)' % note, file=sys.stderr)
    dirs = dirs_of_tests(preset) if cdir else {}
    names = [n for n in names if found(n, dirs.get(n, ''))]
    if not names:
        print('no test of %s matches %r%s' % (preset, what, presets_with(found)),
              file=sys.stderr)
        return 1
    print(','.join(names))
    return 0


def cmd_list(args):
    """Names, so nobody guesses them: components (directory, include path, namespace),
    ctest tests, test cases and headers containing SUBSTR (with --exact, SUBSTR's own:
    exact_match, and the tests the component SUBSTR adds). Never configures."""
    if getattr(args, 'tests', None):
        return cmd_list_tests(args.tests, args.preset)
    sub = (args.substr or '').lower()
    exact = getattr(args, 'exact', False) and sub
    shown = 0
    hidden = {}
    its_dir = component_dir(sub) if exact else None
    dirs = dirs_of_tests(args.preset) if its_dir else {}

    def hit(kind, *texts):
        if exact:
            return exact_match(kind, sub, texts[0].lower()) or \
                kind == 'test' and texts[0] in dirs and below(dirs[texts[0]], its_dir)
        return any(sub in t.lower() for t in texts)

    def out(kind, text):
        nonlocal shown
        if shown < args.limit:
            print('%-6s %s' % (kind, text))
        else:
            hidden[kind] = hidden.get(kind, 0) + 1
        shown += 1

    for name, cdir, incs, ns in components():
        if hit('comp', name, cdir):
            out('comp', '%s  %s  target vtr::%s  include %s  namespace %s' % (
                name, cdir, name, ', '.join('vtr/%s/' % i for i in incs) or '-', ns))
    names, note = list_test_names(args.preset)
    marks = test_marks(args.preset)
    for n in names:
        if hit('test', n):
            out('test', n + marks.get(n, ''))
    files = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=ROOT, capture_output=True,
                           text=True).stdout.split()
    for f in files:
        if f.endswith('.hpp') and '/include/' in f and hit('header', f):
            out('header', f)
    if sub:
        for f in files:
            if '/tests/' not in f and '/web-app/sim' not in f:
                continue
            for i, name in test_cases(f):
                if hit('case', name):
                    out('case', '%s:%d "%s"' % (f, i, name))
    if shown > args.limit:
        print('(%d more: %s; narrow SUBSTR or raise --limit)' % (
            shown - args.limit, ', '.join('%d %s' % (n, kind) for kind, n in hidden.items())))
    if note:
        print('(%s)' % note)
    if shown == 0:
        print('nothing matches %r%s' % (
            args.substr, presets_with(lambda name, _: hit('test', name))))
    return 0 if shown else 1


def positive(text):
    value = int(text)
    if value < 1:
        raise ValueError(text)
    return value


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('-p', '--preset', default='linux-gcc')
    b.add_argument('-k', '--keep-going', action='store_true',
                   help='build everything that can be built; list every distinct error')
    b.add_argument('--lib', metavar='COMPONENT[,COMPONENT]',
                   help="these components' libraries (vtr_<name>), as probe.py --link reads "
                   'them')
    b.add_argument('--includers', metavar='HEADER[,HEADER]',
                   help='the objects of every unit that includes one of these headers, linked '
                   'to nothing (with -k: what a changed header breaks)')
    b.add_argument('--all', action='store_true',
                   help='build the whole tree: without it a build that names no target is '
                   'refused')
    b.add_argument('--at', metavar='REV',
                   help="build the targets from REV's sources in a temporary worktree and "
                   'copy them to --out; this tree and its build/ are left alone')
    b.add_argument('--out', metavar='DIR', help='where --at puts the files and its logs')
    b.add_argument('targets', nargs='*')
    t = sub.add_parser('test')
    t.add_argument('-p', '--preset', '--presets', default='linux-gcc',
                   metavar='PRESET[,PRESET]',
                   help='several run in turn, one line each; no-os stands for ' +
                   ', '.join(NO_OS))
    t.add_argument('--full', action='store_true',
                   help='build the whole tree, however large, for a test that names no build '
                   'target')
    t.add_argument('--repeat', type=positive, metavar='N',
                   help='run each test N times: one line with the passes, times and load; '
                   'every failed run is kept')
    t.add_argument('--load', type=positive, metavar='K',
                   help='with --repeat: keep K processors busy meanwhile')
    t.add_argument('--before', metavar='DIR',
                   help='with --repeat: also run it with the files `build --at REV --out '
                   "DIR` left in DIR, in turn with this tree's")
    t.add_argument('--show', metavar='REGEX',
                   help="print each test's output lines that match, also when it passes "
                   '(at most %d a test); --show "peak resident" shows its memory' % SHOW_MOST)
    t.add_argument('--timeout', type=float, default=None,
                   help='stop after this many seconds (default: twice the test\'s ctest '
                   'TIMEOUT); it shortens a run, it cannot raise the ctest TIMEOUT')
    t.add_argument('--like', metavar='WORD',
                   help='every test of the preset whose name holds WORD (a substring, '
                   'any case; check.py list WORD shows them)')
    t.add_argument('--component-set', metavar='A,B',
                   help='every test these components add, of those the preset registers')
    t.add_argument('--skip-missing', action='store_true',
                   help='leave out, with a [skip] line, a TEST the preset does not register')
    t.add_argument('--plan', action='store_true',
                   help='print the build steps each test needs now (ninja -n); build and '
                   'run nothing')
    t.add_argument('test', nargs='?', help='a ctest name, or several separated by commas '
                   '(exact names; --like takes a substring)')
    t.add_argument('filter', nargs='?', help='a substring of TEST_CASE names, not a glob or '
                   'regex (one TEST only)')
    lint = sub.add_parser('lint')
    lint.add_argument('--fix', action='store_true',
                      help='rewrite files: refill long // comments (rewrap), then clang-format')
    lint.add_argument('--all', action='store_true', help='every source, not just changed ones')
    lint.add_argument('--base', help='lint files changed since this commit (CI)')
    lint.add_argument('--changed', nargs='?', const='main', metavar='REV',
                      help="the files this branch changed since its merge base with REV "
                      "(default main), committed or not")
    lint.add_argument('--format-only', action='store_true',
                      help='clang-format (with --fix: rewrite) and the size rule; no tidy')
    lint.add_argument('files', nargs='*')
    g = sub.add_parser('gate', help='every new-library gate for a component, or several')
    g.add_argument('component', nargs='?',
                   help='directory name: tcp, async-io, virtio; several separated by commas '
                        '(lint and deps run once)')
    g.add_argument('--changed', action='store_true',
                   help="for a batch that is still open: the components this branch changed "
                        "since main's merge base, without the steps their changed files "
                        'cannot reach, each named; a finished item needs `gate NAME`')
    g.add_argument('-k', '--keep-going', action='store_true',
                   help='run every step whatever fails: without it the gate stops when lint '
                        'or deps fails and at its first failed build, and names the steps '
                        'that did not run')
    g.add_argument('--slowest', type=positive, metavar='N',
                   help='name the N slowest tests of each preset')
    g.add_argument('--presets', default=None,
                   help='default linux-gcc,linux-clang,linux-asan, or a platform\'s own; when '
                        'the component has no test there, the others that have one')
    g.add_argument('--base', help='lint files changed since this commit')
    g.add_argument('--no-fix', action='store_true',
                   help='check formatting without rewriting files (CI)')
    g.add_argument('--only', metavar='STEP[,STEP]',
                   help='run only these steps (%s): rerun what failed'
                   % ', '.join(gate.GATE_STEPS))
    g.add_argument('--standalone', action='store_true',
                   help='run the standalone build even when nothing of the component, nor '
                        "what its configure reads, changed since main's merge base")
    pre = sub.add_parser('precheck', help='before a gate, in about a minute: the checks '
                         'that need no test')
    pre.add_argument('component', help='directory name; several separated by commas')
    for name, text in (('includers', 'the units that include a header, and their targets'),
                       ('affected-tests', 'the tests that are built from a header')):
        r = sub.add_parser(name, help=text + '; builds nothing')
        r.add_argument('header', metavar='HEADER[,HEADER]',
                       help='a path, or the name an #include gives it')
        r.add_argument('-p', '--preset', '--presets', default='linux-gcc',
                       metavar='PRESET[,PRESET]')
    r.add_argument('--names', action='store_true',
                   help='only their names, separated by commas, for `check.py test`')
    ls = sub.add_parser('list', help='find test, test-case and header names')
    ls.add_argument('substr', nargs='?')
    ls.add_argument('-p', '--preset', default='linux-gcc')
    ls.add_argument('--limit', type=int, default=40)
    ls.add_argument('--exact', action='store_true',
                    help='only NAME\'s own: the component NAME, its tests, tests NAME and '
                         'NAME_*, headers under a NAME/ directory or named NAME, cases '
                         '"NAME: ..."')
    ls.add_argument('--tests', metavar='NAME|DIR|REGEX',
                    help='only the names of tests, separated by commas for `check.py test`: '
                         'of the component NAME, added below DIR, or that REGEX finds')
    args = ap.parse_args()
    if not shutil.which('cmake'):
        sys.exit('check.py: cmake not found')
    this = sys.modules[__name__]
    if args.cmd in ('build', 'test', 'gate', 'precheck') and not (
            getattr(args, 'plan', False) or getattr(args, 'at', None)):
        from mutate import held
        why = held.refusal(ROOT)
        if why:
            print(why)
            return DID_NOT_RUN
    return {'build': cmd_build, 'test': cmd_test, 'lint': cmd_lint, 'gate': gate.cmd_gate,
            'includers': lambda a: reach.cmd_includers(a, this),
            'affected-tests': lambda a: reach.cmd_affected_tests(a, this),
            'precheck': gate.cmd_precheck, 'list': cmd_list}[args.cmd](args)


if __name__ == '__main__':
    sys.exit(main())
