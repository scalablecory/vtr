#!/usr/bin/env python3
"""Build, test and lint with short, predictable output (for people and agents).

  tools/check.py build [-p PRESET] [-k] [--lib COMPONENT[,..]] [TARGET[,TARGET...] ...]
                                                     build (configures the preset if needed)
  tools/check.py build [-p PRESET] --all             the whole tree
  tools/check.py build [-p PRESET] --at REV --out DIR TARGET...   a past revision's binaries
  tools/check.py test  [-p PRESET[,PRESET]] [--timeout S] TEST[,TEST...] [FILTER]
  tools/check.py test  [-p PRESET] [--like WORD] [--component-set A,B] [--without LABEL,..]
                       [-j N] [-k] [TEST,...]                build what they need, run them
  tools/check.py test  --changed [-p PRESET]         the tests of the components whose code the
                                                     branch changed, on linux-gcc and linux-clang
  tools/check.py test  --users A,B [--yes]           the tests of the programs they are in
  tools/check.py test  --dependents A,B [--yes]      the tests of what uses these components
  tools/check.py test  --show REGEX TEST[,TEST...]   its matching output lines, passing or not
  tools/check.py test  --repeat N[--load K] [--before DIR] TEST[,TEST...]   flaky or not
  tools/check.py test  --plan [-p PRESET] TEST[,TEST...]   the build steps each needs now
  tools/check.py lint  [--fix] [--all] [--changed [REV]] [FILE ...]
                                                     clang-format + clang-tidy on changed files,
                                                     check-spec on the mutation specs they touch,
                                                     tools/lint/py_lint.py on changed .py files
  tools/check.py gate  [--no-fix] [--only STEP[,STEP]] [--standalone] [--slowest N]
                       [--again] [--yes] [-k] COMPONENT[,COMPONENT...]
                                                     all new-library gates for each component;
                                                     --yes when it likely takes over 20 minutes
  tools/check.py done  [--plan]                      once, when a feature is finished: what its
                                                     change needs, ten minutes (tools/done.py)
  tools/check.py gate  --price COMPONENT[,COMPONENT...]
                                                     what it would take, and nothing runs
  tools/check.py gate  --changed                     for an open batch: the gates of what the
                                                     branch changed, as far as it reaches
  tools/check.py precheck COMPONENT[,COMPONENT...]   before a gate: what takes seconds of it
  tools/check.py precheck --tree                     the part of that which judges the whole tree
  tools/check.py warm [-j N] [--only STEP[,STEP]] COMPONENT[,COMPONENT...]
                                                     builds what their gate (with the same --only)
                                                     needs, presets side by side (tools/warm.py)
  tools/check.py list  [SUBSTR]                      components, tests, test cases, headers
  tools/check.py list  --tests NAME|DIR|REGEX [-p PRESET]      test names for `test`
  tools/check.py includers HEADER[,..] [-p PRESET[,..]]        what a header change reaches,
  tools/check.py affected-tests HEADER[,..] [-p ..] [--names]  without a build
  tools/check.py build --includers HEADER[,..] -k    compile only the units that include it

Every step prints one status line, `[ok]` or `[FAIL]`. A failure adds a short excerpt (the
first distinct compiler errors, failed checks, or the tail of the output) and the path of
the full log under build/logs/. A build's line says what ninja did (`N steps` or `up to
date`), and fails when a dry run still finds a compile or link of a named target out of
date. While another ninja builds in the same directory a build waits, ten minutes at most,
and a `[note]` says for whom (tools/build_turn.py). The exit status is 0 only if every step
passed; it is 2 when nothing was built or run (a refusal, wrong usage) and 1 for a failure. A
test that this machine is known to skip (tools/known_skips.json) is `[SKIP]` with the reason,
and `test` ends with 4 when nothing else kept it from passing; any other skip is a failure. An
option that takes one value and is given two is a usage error (tools/once.py): several presets
go with a comma. The output is already short:
don't filter it through grep or tail (a filter once hid a failure).

TEST is a ctest name (`check.py list` finds them), exact; several are separated by commas.
FILTER is a substring of test-case names (not a glob or regex) for in-tree harness
binaries (`netstack_test "zero window"`, one TEST only); it runs the binary directly. A TEST that
is divided (SHARDS: `drive_erase_test_1` to `_4`) goes by its name without the number too: all of
its parts, or with FILTER the case, wherever it is.
`--like WORD` adds every test of the preset whose name holds WORD (any case), and
`--component-set A,B` every test those components add (their CMake files, read by
tools/cmake_tests.py), only those the preset registers; neither takes FILTER. One list serves
several presets: a TEST that only another preset has is left out and named at the end, with the
presets that have it. With a name that no preset has nothing is built or run (exit 2), and the
nearest names are given; a list of which nothing is left fails. `build --lib A,B` builds
those components' libraries (`vtr_<name>`, what `probe.py --link` reads). `lint --changed`
lints what the branch changed since main's merge base (or REV's), as `--base main`; its
changed `.py` files must compile and import nothing unused, and the lines added to them
are at most 100 characters. `test --plan` prints, per TEST, the build steps `ninja -n`
finds for its targets (a whole tree for a test with none), and the total for them all,
and builds and runs nothing: a name that would rebuild half the tree shows first. A
harness run in which no test case ran fails, and so does a test that was skipped.

A whole tree is built only when asked for: `build` without a target needs `--all`, and `test`
refuses one of over 600 steps for a test with no `build-target:` label unless `--full` is given; a
build of over 300 steps is said before it starts. `test -p A,B` (or `-p no-os`, the five presets
without an operating system) prints a line per preset, all output for one that fails, and leaves out
with a `[skip]` line the tests a preset does not register; a TEST that none registers fails. Two
presets run at a time and share the jobs of one (tools/preset_runs.py; in turn with --repeat).
`build -p A,B` builds on each. Several tests run at a time, as in the tiers: `-j N`, else as many as
$CTEST_PARALLEL_LEVEL or $CMAKE_BUILD_PARALLEL_LEVEL says, else 8. Each has a ctest, a log and a
time limit of its own; their lines come in the order asked for. A test with a RESOURCE_LOCK or a
fixture, or labelled `quiet`, runs alone after the others, and so does again a QEMU test that ran
out of time beside them (tools/test_jobs.py). Each has a temporary directory of its own, and a
`[note]` line names what it left there (not with --repeat); a failed test's stays until the next run
(tools/test_tmp.py). `test --show REGEX` prints the matching lines of each test's output after its
status line. A test that a signal ended says which one, and whether the kernel killed for memory
meanwhile; every test's log ends with its peak resident size (`--show 'peak resident'`), which is
never under ctest's own, about 16 MB. A TEST that only other presets register fails and names them.
The logs of failed tests, configures and builds are kept, the last five of each test and preset
(build/logs/*.failed-TIME*.log). `test --repeat N` prints one line per test: how many of N runs
passed, skipped and failed, their least, median and greatest time, and the load; `--load K` keeps K
processors busy meanwhile. Every failed run's log is kept. `--before DIR` runs the test's command in
turn with the files in DIR and with this tree's. `build --at REV --out DIR` makes those files: it
builds TARGETs from REV's sources with REV's own CMake files in a temporary worktree, removed at the
end however the run ends (one killed outright leaves it to the next run), and copies them to DIR
with the logs. When REV is too old it says so and leaves nothing: it lacks the preset (its presets
are listed), or its configure or build fails with this machine's tools (the first errors are shown).
A binary that opens a source file by its compiled-in path does not find it afterwards. `includers`
and `affected-tests` read the sources' #includes and build.ninja (tools/reach.py). An `[INCOMPLETE]`
line (on stderr) says what they cannot know, and their count is then "at least": a preset that does
not compile some of the sources, or is not configured, a generated header not written yet, a test
that names no target. `affected-tests -p all` needs no build tree (tools/preset_reach.py): each
preset that has such a test, with those that none before it has.

`build -k` keeps going and lists every distinct compiler error (after a move or rename). `gate`
first says how long it will take, by the last times of its steps in this checkout. It then runs what
`precheck` does, with the formatting of the changed files (`--no-fix` only checks them; its last
line names the files it rewrote, to read again and commit), then clang-tidy and `ci.sh deps`, before
any test. A `[run]` line says when each step starts. The gate stops when one of these fails and at
the first configure or build that fails, and its last lines then name the steps that did NOT RUN;
`-k` (`--keep-going`) runs every step whatever fails, but for the checks that take seconds, which
come first and end the gate. A failed test stops nothing. A component whose tests passed before on
the very same files, with all that they were built from, the tools and the compilers, is not tested
again and a line says so; `--again` tests it (tools/gate_record.py). When nothing failed but tests
that skipped, the last line says whether each skip is known on this machine
(tools/known_skips.json): the gate has failed all the same. It runs every test of the component
(tools/own_tests.py says which these are) and names, with the reason, each that it could not: one
that only an image's preset has, a page's without a browser here. It ends with the build and test
time of each preset and its slowest steps, marks each test of a minute or more, and names the
mutation entries of the branch that no run has judged. Its standalone step builds and tests the
component alone, and is skipped when no file of the component, no CMake file of a component it
requires, nothing under cmake/ and no tool its build runs changed since main's merge base;
`--standalone` runs it anyway. The QUIC interop runner's cases run on linux-gcc only, when the QUIC
path changed. The step `consumer` compiles all libraries' headers in one program when the branch has
a new public header, and `models` runs the tests that a changed testing/ header reaches and only
other presets have (an image's), six at most, the others named. The step `sizes` runs the tests of
other components that compare a size or a count of a program with the branch's change in it
(tools/size_tests.py), twelve at most on each preset of this gate. The step `users` compiles the
sources of others that include a changed public header, for two minutes, says what that header newly
brings, and runs the tests of others that use the component where these are cheap, for four minutes
at most (tools/users_run.py); the other lists it names, each with its price and its command.
The step `careless` runs the examples that the branch changed with bad names and files and a full
disk (tools/usage/careless.py), for 50 s a component after they are built; it fails for a new fault,
not for one that tools/usage/careless_known.json lists. With `--presets` a component that has no
test on them is left out, with a line, when another has some: its verdict is `NOT TESTED`.
`gate --changed` finds the components itself and also leaves out the tests and the link probe where
the changed files cannot reach them, each named with its reason (tools/gate_reach.py): it is for a
batch that is still open, a finished item needs `gate NAME`. `precheck` runs what takes seconds of a
gate and names the rest. `--only STEP[,STEP]` runs only those of lint, deps, tests, release,
standalone, consumer, models, sizes, users, careless and probe (naming standalone runs it whatever
changed), to rerun what failed; its last line names the steps that ran, never "all steps passed".
`--only lint,release,careless,examples` is the short gate of a component of which only examples and
guides changed, and refuses any other: `examples` runs the tests that such a change reaches, on
linux-asan (tools/gate_examples.py). A gate of several components ends with a line per component,
naming the steps it failed (`tests linux-clang`, `release`, `standalone`). The default preset is
linux-gcc.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import contextlib
import difflib
import functools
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
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
LOGS = os.path.join(ROOT, 'build', 'logs')
SOURCE_DIRS = ('libraries/', 'hal/', 'platforms/', 'tools/', 'examples/', 'tests/', 'benchmarks/')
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


# ctest's limit, and this tool's own.
TIMED_OUT_RX = re.compile(r'\*\*\*Timeout|^check\.py: timed out after', re.M)


def rel(line):
    return line.replace(ROOT + '/', '')


def log_path(name):
    """The file for the output of `name`. One of many tests is cut, with a number of the whole:
    a file's name has 255 bytes, and keep_failed adds to it."""
    os.makedirs(LOGS, exist_ok=True)
    if len(name) > 150:
        name = '%s-%08x' % (name[:150], zlib.crc32(name.encode()))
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


def report(ok, what, secs, log, excerpt=(), noted=True):
    """Prints a step's line, and why it failed; the last line of `test` and of `gate` repeats that
    (tools/failures.py), unless the caller notes it itself (`noted` False)."""
    print('[%s] %s (%.1f s)' % ('ok' if ok else 'FAIL', what, secs))
    if not ok:
        if noted:
            failures.note(what.removeprefix('test ') if what.startswith('test ') else
                          failures.shortened(what), failures.first(excerpt))
        for line in excerpt:
            print('    ' + line)
        print('    log: ' + os.path.relpath(log, ROOT))


# Seconds from which a test is a defect to fix (CLAUDE.md, "Three tiers").
SLOW = 60


def slow_note(tests):
    """The line that marks tests of a minute or more: [(seconds, name)]."""
    return '[note] over a minute, which is a defect to fix (shrink or split it): ' + ', '.join(
        '%s %.0f s' % (name, secs) for secs, name in tests)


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
    """Configures build/<preset> when it is not configured from this checkout, or when its
    cache is not what its preset gives now (tools/preset_cache.py). True when it is."""
    if configured_here(preset) and not preset_cache.differing(ROOT, preset):
        preset_cache.remember(ROOT, preset)
        return True
    with configuring(preset):
        # Asked again: another process may have configured it while this one waited.
        here = configured_here(preset)
        differs = preset_cache.differing(ROOT, preset) if here else []
        if here and not differs:
            return True
        if here:
            print('[note] build/%s has %s: configuring it again' % (
                preset, preset_cache.told(differs)), flush=True)
        else:
            print('[note] build/%s is not configured from this checkout: configuring it; what is '
                  'asked of it is then built from nothing' % preset, flush=True)
        cache = os.path.join(ROOT, 'build', preset, 'CMakeCache.txt')
        # CMake refuses another checkout's cache, and reads a toolchain file only without one.
        if os.path.exists(cache) and (
                not here or any(v == preset_cache.TOOLCHAIN for v, _, _ in differs)):
            os.remove(cache)
        return configure(preset, [v for v, _, wants in differs if wants is None])


def configuring(preset):
    """Held while CMake configures build/<preset>, so two processes never do so at once."""
    return preset_cache.lock(log_path(preset + '-configure')[:-len('.log')] + '.lock')


def configure(preset, unset=()):
    """Runs CMake for the preset, without the cache variables `unset`, and reports it; a
    failure's log is kept. True when it passed."""
    log = log_path(preset + '-configure')
    st, out, secs = run(['cmake', '--preset', preset, *(a for v in unset for a in ('-U', v))], log)
    report(st == 0, 'configure ' + preset, secs, keep_failed(log) if st else log,
           compiler_errors(out))
    if st:
        return False
    kept = preset_cache.remember(ROOT, preset)
    if kept:
        print('[note] build/%s keeps %s: a CMake file sets it' % (preset, preset_cache.told(kept)))
    return True


def gcc_cross_tidy_args(preset):
    """clang-tidy arguments for a preset compiled by a cross GCC (qemu-cortex-m, decision
    0038; qemu-riscv32, decision 0041): clang does not find that GCC's own freestanding
    libstdc++ and newlib headers, so they are passed as GCC reports its search list.
    Empty for any other preset."""
    cache = os.path.join(ROOT, 'build', preset, 'CMakeCache.txt')
    if not os.path.exists(cache):
        return []
    with open(cache, errors='replace') as f:
        text = f.read()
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
    with build_turn.turn(os.path.join(ROOT, 'build', preset)) as late:
        if late:
            return no_turn('build ' + preset, late)
        return build_now(preset, targets, keep_going)


def no_turn(what, why):
    """Says that `what` was not done because of another ninja (build_turn.turn), and is False."""
    print('[FAIL] %s: %s: wait until it has ended, and give this command again' % (what, why))
    failures.note(what, why)
    return False


def build_now(preset, targets, keep_going):
    cmd = ['cmake', '--build', '--preset', preset]
    for t in targets:
        cmd += ['--target', t]
    if keep_going:
        cmd += ['--', '-k', '0']
    log = log_path(preset + '-build')
    # Of two presets' builds none goes on unseen when this call is ended.
    contained = {'contained': True} if preset_runs.room.shared else {}
    st, out, secs = run(cmd, log, **contained)
    if st != 0 and "rebuilding 'build.ninja': subcommand failed" in out:
        # A value that only CMake can read (preset_cache.asked leaves it out) may be why.
        with configuring(preset):
            cst, _, _ = run(['cmake', '--preset', preset], log_path(preset + '-configure'))
        if cst == 0:
            st, out, secs = run(cmd, log, **contained)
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
    with build_turn.turn(build_dir, reads=True) as late:  # what one is making is not stale
        if late:
            return [late]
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


def ctest_infos(preset, names):
    """{name: (command list, properties dict)} of those of `names` that ctest lists, from one
    listing: it holds every test of the tree, and asked for once a name it took 0.4 s each."""
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return {}
    wanted, found, programs = set(names), {}, None
    for t in json.loads(p.stdout).get('tests', []):
        if t['name'] in wanted:
            command = t.get('command')
            if not command:
                programs = programs if programs is not None else ctest_file_commands(
                    os.path.join(ROOT, 'build', preset))
                command = programs.get(t['name'], [])
            found[t['name']] = command, {pr['name']: pr['value']
                                         for pr in t.get('properties', [])}
    return found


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
    """The tests that ctest runs on `preset`: without those that a CMake file disabled, of which
    ctest says "Not Run" and ends with 0."""
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return []
    return [t['name'] for t in json.loads(p.stdout).get('tests', []) if not disabled(t)]


def disabled(test):
    """Whether a CMake file disabled the `test` of ctest's listing."""
    return any(p['name'] == 'DISABLED' and p['value'] for p in test.get('properties', ()))


def is_disabled(presets, name):
    """Whether one of `presets` has the test `name`, disabled."""
    return any(bool(props.get('DISABLED')) for p in presets
               for _, props in ctest_infos(p, [name]).values())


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
    if keep and TIMED_OUT_RX.search(out):  # what it was doing then
        own = [l for l in lines if re.match(r'\d+: ', l)] or lines
        keep += ['its last output:'] + [l for l in own if l.strip()][-8:]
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
    """`build`, on each preset of `-p A,B` in turn, whatever came of the one before."""
    presets = presets_named(args.preset)
    if not presets:
        print('[FAIL] -p names no preset')
        return DID_NOT_RUN
    if len(presets) > 1 and (getattr(args, 'at', None) or getattr(args, 'out', None)):
        print('[FAIL] --at puts one preset\'s files in DIR; give one preset')
        return DID_NOT_RUN
    return worst([build_on(argparse.Namespace(**{**vars(args), 'preset': p}))
                  for p in presets])


def build_on(args):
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


def find_tests(preset, names):
    """ctest_infos of `names`, configuring again once if one is not known (a test added since
    the last configure); prints names like one that does not exist, which is left out."""
    infos = ctest_infos(preset, names)
    if any(n not in infos for n in names):
        with configuring(preset):
            again = configure(preset)
        infos = ctest_infos(preset, names) if again else infos
    for name in names:
        if name not in infos:
            tell_unknown([preset], name)
    return infos


def parts_of(name, known):
    """The tests NAME_1, NAME_2, ... of `known`, in order: a binary with SHARDS (cmake/vtr.cmake)
    is divided into these, and no test has its own name."""
    if name in known:
        return []
    parts = [n for n in known if re.fullmatch(re.escape(name) + r'_[1-9]\d*', n)]
    return sorted(parts, key=lambda n: int(n.rpartition('_')[2]))


def with_parts(names, known, case=None):
    """`names` with all the parts of a divided test in its place. For a FILTER `case` one part is
    enough: it is run without ctest, and the binary then looks through all of its cases."""
    chosen = []
    for name in names:
        parts = parts_of(name, known)
        if len(parts) > 1:
            print('[note] %s is divided into %s to %s: %s' % (
                name, parts[0], parts[-1], 'all of them' if case is None else
                'the case is looked for in the whole binary'))
            parts = parts if case is None else parts[:1]
        chosen += parts or [name]
    return list(dict.fromkeys(chosen))


def nearest(name, names):
    """The names of tests that `name` was most likely meant to be: the test that runs an example
    of that name first."""
    runs = [n for n in (name + '_runs',) if n in names]
    close = difflib.get_close_matches(name, names, n=5, cutoff=0.5) or \
        [n for n in names if name in n]
    return list(dict.fromkeys(runs + close))[:5]


def tell_unknown(presets, name):
    """Prints that none of `presets` has a test `name`, and what may have been meant."""
    if is_disabled(presets, name):
        by = dict.fromkeys(n for p in presets for n, (_, props) in ctest_infos(
            p, test_names(p)).items() if 'build-target:' + name in props.get('LABELS', ()))
        print('[FAIL] %s is disabled in its CMake file: ctest never runs it%s' % (
            name, '; its program is run by ' + ', '.join(by) if by else ''))
        return
    names = list(dict.fromkeys(n for p in presets for n in test_names(p)))
    close = nearest(name, names)
    print('[FAIL] no ctest test named %r in %s%s' % (
        name, ', '.join(presets), ('; similar: ' + ', '.join(close)) if close else
        ' (find names with: tools/check.py list SUBSTR)'))
    if name + '_runs' in names:
        print('    %s is a program; the test that runs it is %s_runs' % (name, name))
    if name in preset_names():
        print('    %s is a preset: several go after -p with commas, -p %s,%s' % (
            name, presets[0], name))
        return
    elsewhere = [p for p in presets_with(name) if p not in presets]
    if elsewhere:
        print('    %s is a test of %s: tools/check.py test -p %s %s' % (
            name, ', '.join(elsewhere), elsewhere[0], name))


@functools.cache
def every_listed_test():
    """{preset: its listed_tests}: 40 s in turn on a busy machine, so four at a time."""
    names = preset_names()
    with ProcessPoolExecutor(4) as pool:
        return dict(zip(names, pool.map(listed_tests, names)))


def presets_with(name):
    """The presets whose CMake files add the test `name`."""
    return [p for p, tests in every_listed_test().items() if name in tests]


def sort_absent(presets, absent):
    """Of the names `absent` on `presets`: ([a word for each that is a test all the same, with the
    presets that have it], [those that no preset has])."""
    others, unknown = [], []
    for name in absent:
        if is_disabled(presets, name):
            unknown.append(name)
            continue
        having = presets_with(name)
        rest = [p for p in having if p not in presets]
        if rest:
            others.append('%s (of %s)' % (name, ', '.join(rest)))
        elif having:
            others.append('%s (added on a condition that this build does not meet)' % name)
        else:
            unknown.append(name)
    return others, unknown


def unknown_before(presets, text):
    """The names of the list `text` that no preset has, before any of `presets` is configured or
    built. None when the CMake files of one cannot be read: its run finds them."""
    known = {n for p in presets for n in test_names(p)}
    absent = [n for n in dict.fromkeys((text or '').split(','))
              if n and n not in known and not parts_of(n, known)]
    listed = every_listed_test() if absent else {}
    if not absent or not all(listed.get(p) for p in presets):
        return []
    return [n for n in sort_absent(presets, absent)[1]
            if not any(parts_of(n, tests) for tests in listed.values())]


def refuse_unknown(presets, unknown):
    """Says of each of `unknown` what may have been meant. The others don't run: they would end
    in a failure all the same, minutes later."""
    for name in unknown:
        tell_unknown(presets, name)
    print('[FAIL] nothing was run, as no preset runs such a test: %s' % ', '.join(unknown))
    return DID_NOT_RUN


def preset_names():
    """The names of the configure presets a build can use."""
    with open(os.path.join(ROOT, 'CMakePresets.json'), encoding='utf-8') as f:
        return [p['name'] for p in json.load(f)['configurePresets']
                if not p.get('hidden') and p['name'] != 'base']


def listed_tests(preset):
    """The preset's ctest names as its CMake files read, configured or not (0.3 to 2 s); none when
    they cannot be read."""
    try:
        return frozenset(cmake_tests.test_names(preset, ROOT))
    except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError):
        return frozenset()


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


def component_test_names(preset, name, cdir, known):
    """The names of `known` (the preset's ctest names) that are tests of the component `name`
    in `cdir` (tools/own_tests.py). None when the CMake files cannot be read."""
    try:
        dirs = cmake_tests.test_dirs(preset, ROOT)
    except own_tests.UNREADABLE as e:
        print('[FAIL] tests of %s: tools/cmake_tests.py cannot read %s: %s'
              % (name, preset, str(e)[:160]))
        return None
    own = own_tests.of(dirs, name, cdir, own_tests.components(ROOT))
    return [n for n in known if n in own]


def selected_tests(args, preset, several=False):
    """The test names from TEST, --like WORD (every test name holding WORD, as `check.py list WORD`
    shows them), --component-set A,B (every test of those components), --users A,B (those of the
    compositions that they are in, component_users.py) and --dependents A,B (those of others that
    are built from them), in that order, each once; None after printing why when the selection
    fails. `several`: other presets are tested too, so one without any of the tests is no
    failure."""
    names = [n for n in (args.test or '').split(',') if n]
    like = getattr(args, 'like', None)
    comps, within, used = ([c for c in (getattr(args, o, None) or '').split(',') if c]
                           for o in ('component_set', 'users', 'dependents'))
    asked = like or comps or within or used
    if asked:
        if args.filter is not None:
            print('[FAIL] FILTER applies to one TEST, not to --like, --component-set, --users or '
                  '--dependents')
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
            own = component_test_names(preset, c, cdir, known)
            if own is None:
                return None
            if not own:
                print('[skip] --component-set: %s has no test on %s' % (c, preset))
            names += own
        for c in within:
            import component_users  # what it imports is dear, and only this needs it
            cdir = component_dir(c)
            if cdir is None:
                print('[FAIL] --users: no component %r (tools/check.py list %s)' % (c, c))
                return None
            users = component_users.users_tests(preset, c, cdir, ROOT)
            if users is None:
                return None
            names += users
        if used:
            users = dependents_tests(preset, used, known)
            if users is None:
                return None
            if not users:
                print('[skip] --dependents: no test of another component on %s is built from %s'
                      % (preset, ', '.join(used)))
            names += users
    names = list(dict.fromkeys(names))
    if asked:
        print('test: %d test(s) selected: %s' % (len(names), ', '.join(names[:12]) +
                                                 (' ...' if len(names) > 12 else '')))
    if not names and not (several and asked):
        print('[FAIL] no test to run: give TEST, --like WORD, --component-set A,B, --users A,B or '
              '--dependents A,B')
        return None
    return names


def dependents_tests(preset, names, known):
    """Those of `known`, the preset's tests, that are built from the include/ or src/ of one of the
    components or header sets `names` and are no test of theirs; None after saying why not."""
    dirs = gate.gated_dirs(names)
    for n in names:
        if dirs[n] is None:
            print('[FAIL] --dependents: no component %r (tools/check.py list %s)' % (n, n))
            return None
    built = reach.users_tests(sys.modules[__name__], preset, list(dirs.values()))
    own = [component_test_names(preset, n, dirs[n], known) for n in names]
    if built is None or None in own:
        return None
    return [t for t in known if t in set(built) - set().union(*own)]


def dependents_too_long(args, preset, names):
    """Prints how long the tests of a --dependents or --users run will take. Whether that is over
    the time for the end of a batch, without --yes: then the command that goes on is printed, and
    the components whose tests they are, to choose some."""
    import merge_cost  # it imports this module, and only this needs it
    build, tests, never = merge_cost.one_run(
        ROOT, preset, names, test_jobs.jobs(getattr(args, 'jobs', None)),
        gate_price.mutate_times.worktrees(ROOT))
    print('[note] %s: %d tests of %s, likely %s to build (less by what ccache '
          'has) and %s to run%s' % (
        '--dependents' if getattr(args, 'dependents', None) else '--users', len(names), preset,
        merge_cost.length(build), merge_cost.length(tests),
        ', %d of them never timed' % never if never else ''), flush=True)
    if getattr(args, 'yes', False) or build + tests <= gate_price.LIMIT:
        return False
    refuse('test: likely over the %d minutes for the end of a batch' % (gate_price.LIMIT // 60),
           '--yes')
    dirs = cmake_tests.test_dirs(preset, ROOT)
    owners = {d: n for n, d in own_tests.components(ROOT).items()}
    counts = {}
    for name in names:
        at = dirs.get(name, '')
        while at and at not in owners:
            at = os.path.dirname(at)
        counts[owners.get(at, 'none')] = counts.get(owners.get(at, 'none'), 0) + 1
    print('  or some of them, --component-set A,B: ' + ', '.join(
        '%s %d' % c for c in sorted(counts.items(), key=lambda c: -c[1])))
    return True


def registered(preset, names, known):
    """(those of `names` that the preset registers, the others), configuring once first if any is
    missing in `known`, its tests (one added since the last configure)."""
    if not all(n in known for n in names):
        configure(preset)
        known = set(test_names(preset))
    return [n for n in names if n in known], [n for n in names if n not in known]


# The steps above which `check.py test` says how much it builds, and above which it does not
# build a whole tree nobody asked for. Both are plan/tools.md B1's numbers: a no-OS tree is
# 230 to 320 steps, which is minutes, and linux-gcc's over 2,000, which took up to 31.
WARN_STEPS = 300
REFUSE_STEPS = 600
# The status of a command that neither built nor ran anything: argparse's for wrong usage. A
# failed build or test is 1, so a caller (mutate.py) can tell them apart.
DID_NOT_RUN = 2
# The status of `test` when every test passed but for those that this machine is known to skip,
# as mutate.py's: no failure, and no pass.
KNOWN_SKIPS = 4


def worst(statuses):
    """The status of a run made of runs with these."""
    return next((s for s in (1, DID_NOT_RUN, KNOWN_SKIPS) if s in statuses), 0)


def refuse(why, option):
    """Prints why nothing was done, and this command with OPTION, which does it."""
    print('[REFUSED] %s:\n    %s' % (why, shlex.join(
        ['tools/check.py', sys.argv[1], option] + sys.argv[2:])))


def refreshed(preset):
    """Regenerates build/<preset>'s ninja files if a CMake file changed: until then ninja and
    ctest know only the old targets, tests and labels, so nothing is chosen from them before.
    False when CMake fails, which it says."""
    with build_turn.turn(os.path.join(ROOT, 'build', preset)) as late:
        if late:
            return no_turn('build %s build.ninja' % preset, late)
        st, _, _ = run(['cmake', '--build', '--preset', preset, '--target', 'build.ninja'],
                       log_path(preset + '-refresh'))
    # From the preset, for a cache variable that it gained (as `build` does).
    return st == 0 or configure(preset)


def manifest_is_old(preset):
    """Whether a CMake file changed since build/<preset> was configured (or ninja cannot
    tell)."""
    return planned_steps(os.path.join(ROOT, 'build', preset), {'build.ninja'}) != 0


def may_build(preset, per_test, fresh, full, n):
    """Whether `test` goes on to build what PER_TEST ({test: targets, None for the whole
    tree}) needs, N steps (planned_steps' answer); says how much that is when it is much, or
    the tree is FRESH."""
    whole = [name for name, targets in per_test.items() if targets is None]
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


def presets_named(text):
    """The presets of `-p A,B`."""
    presets = []
    for name in text.split(','):
        presets += NO_OS if name == 'no-os' else [name] if name else []
    return list(dict.fromkeys(presets))


# The options of `test` that say how it builds and runs.
OF_A_RUN = ('repeat', 'load', 'before', 'show', 'timeout', 'yes', 'jobs', 'keep_going', 'stack')


def cmd_test(args):
    """`test`. When something failed, the last line names each failed test with its first failure,
    also of several presets, for a reader who sees only the end."""
    failures.start()
    status = test_as_asked(args)
    if status in (1, DID_NOT_RUN) and failures.found:  # else the line above says it all
        print(failures.closing('test'))
    return status


def test_as_asked(args):
    changed = getattr(args, 'changed', False)
    # The two compilers' warnings and frames differ, so a change is tested on both.
    presets = presets_named(args.preset if args.preset is not None else
                            'linux-gcc,linux-clang' if changed else 'linux-gcc')
    idle = ['--' + name.replace('_', '-') for name in OF_A_RUN if getattr(args, name, None)] \
        if getattr(args, 'plan', False) else []
    if idle:
        print('[FAIL] --plan builds and runs nothing, so it does not go with %s' % ', '.join(idle))
        return DID_NOT_RUN
    if changed:
        names = gate.changed_components()
        if names is None:
            return DID_NOT_RUN
        args.component_set = ','.join(
            names + [n for n in (args.component_set or '').split(',') if n and n not in names])
    for option in ('load', 'before'):
        if getattr(args, option, None) and not getattr(args, 'repeat', None):
            print('[FAIL] --%s goes with --repeat N' % option)
            return DID_NOT_RUN
    if getattr(args, 'stack', None) and (getattr(args, 'repeat', None) or any(
            not p.startswith('linux-') or p == 'linux-aarch64' for p in presets)):
        print('[FAIL] --stack runs a program of this machine\'s Linux once: it goes with neither '
              '--repeat nor another system\'s or processor\'s preset')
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


def in_one_preset(args, preset):
    """test_presets' part of one preset, which prints: (its status, the tests it registers, its
    seconds, what failed as failures.found has it, which temporary directories stay)."""
    start, ran, noted = time.monotonic(), [], len(failures.found)
    status = test_preset(args, preset, ran) if ensure_configured(preset) else 1
    return status, ran, time.monotonic() - start, failures.found[noted:], sorted(
        test_tmp.run_dir.kept)


def in_turn(args, presets):
    """What preset_runs.run_all gives, of one preset after another in this process."""
    for preset in presets:
        text, noted = io.StringIO(), len(failures.found)
        with contextlib.redirect_stdout(text):
            gave = in_one_preset(args, preset)
        del failures.found[noted:]
        yield preset, text.getvalue(), gave, 0


def beside(args, presets):
    """The same of two presets at a time, each in a process of its own."""
    # Made here, or it would go, or stay, with the process of one preset.
    folders = [test_tmp.base(w) for w in {p.startswith('windows-') for p in presets}]
    for preset, text, gave, ended in preset_runs.run_all(
            presets, lambda preset: in_one_preset(args, preset), processors.build_jobs(),
            test_jobs.jobs(getattr(args, 'jobs', None))):
        if gave is None:
            text += '[FAIL] %s: its run ended without an answer (%s)\n' % (
                preset, 'signal %d' % -ended if ended < 0 else 'exit status %d' % ended)
            gave = 1, [], 0.0, [], filter(None, folders)
        yield preset, text, gave, ended


def test_presets(args, presets):
    """`test -p A,B`: one line per preset, with all its output when it fails; two presets at a
    time (tools/preset_runs.py), each line as soon as those before it are out. A preset is asked
    only for the tests it registers; a TEST that none registers fails."""
    if unknown := unknown_before(presets, args.test):
        return refuse_unknown(presets, unknown)
    statuses, found = [], set()
    runs = (beside if preset_runs.side_by_side(args, presets) else in_turn)(args, presets)
    for preset, text, (status, ran, secs, failed, kept), _ in runs:
        for folder in kept:
            test_tmp.run_dir.keep(folder)
        failures.found.extend(map(tuple, failed))
        lines = text.splitlines()
        if status in (1, DID_NOT_RUN) and not failed:
            # What stopped it is printed, and another preset's lines may follow.
            failures.note(preset, next((
                l.partition('] ')[2].removeprefix(preset + ': ').rstrip(':')
                for l in lines if l.startswith(('[FAIL]', '[REFUSED]'))), 'no test ran'))
        found.update(ran)
        # With --show a passing test's own line stays too: it says whose lines follow it.
        if status == 0 and not getattr(args, 'plan', False) and not getattr(args, 'show', None):
            lines = [l for l in lines if l.startswith(('[skip]', '[note]', '[ok] repeat'))]
        for line in lines:
            print(line)
        if ran and status != DID_NOT_RUN:
            print('[%s] %s: %d test(s) (%.1f s)' % (
                {0: 'ok', KNOWN_SKIPS: 'SKIP'}.get(status, 'FAIL'), preset, len(ran), secs),
                  flush=True)
        statuses.append(status)
    missing = [n for n in dict.fromkeys((args.test or '').split(','))
               if n and n not in found and not parts_of(n, found)]
    if any(s in (1, DID_NOT_RUN) for s in statuses) and not found:
        return worst(statuses)  # it says why
    others, unknown = sort_absent(presets, missing)
    if others:
        print('[%s] not run, a test of none of these presets: %s' % (
            'skip' if found else 'FAIL', '; '.join(others)))
    for name in unknown:
        tell_unknown(presets, name)
    if unknown or not found:
        none = 'on none of %s: %s' % (', '.join(presets), ', '.join(unknown or missing) or
                                      'any test asked for')
        print('[FAIL] ' + none)
        if failures.found:  # whose line comes after this one
            failures.note(none)
        return 1
    return worst(statuses)


def test_preset(args, preset, several=None):
    """Builds what the tests need and runs them on one preset; the exit status. `several`,
    a list, when other presets are tested too: it gets the tests this one registers."""
    fresh = not configured_here(preset)
    # Before the tests are chosen: an old list lacks those a merge added, and the targets
    # that the others need since.
    if not ensure_configured(preset) or not (fresh or refreshed(preset)):
        return 1
    names = selected_tests(args, preset, several is not None)
    if names is None:
        return 1
    known = test_names(preset)
    names = with_parts(names, known, args.filter)
    if args.filter is not None and len(names) != 1:
        print('[FAIL] FILTER applies to one test binary; give one TEST with it')
        return 1
    others = []
    if several is not None:
        absent = [n for n in names if n not in known]
        names = [n for n in names if n in known]
        several += names
        if absent or not names:
            print('[skip] not tests of %s: %s' % (preset, ', '.join(absent) or 'all'))
        if not names:
            return 0
    else:
        names, absent = registered(preset, names, known)
        # A list serves several presets; one of which nothing is left has tested nothing.
        others, unknown = sort_absent([preset], absent) if names else ([], absent)
        if names and unknown:
            return refuse_unknown([preset], unknown)
        for name in unknown:
            tell_unknown([preset], name)
        if not names:
            print('[FAIL] nothing to run: none of these is a test of %s' % preset)
            return 1
    infos = find_tests(preset, names)
    if len(infos) < len(names):
        return 1
    status = run_found(args, preset, [(n, infos[n]) for n in names], fresh, several)
    # What did not run comes last, after the others' results.
    if others:
        print('[skip] not run, no test of %s: %s' % (preset, '; '.join(others)))
        if status == 0 and not (getattr(args, 'plan', False) or getattr(args, 'without', None)):
            print('%d of %d passed, %d not in this preset' % (
                len(names), len(names) + len(others), len(others)))
    return status


def run_found(args, preset, infos, fresh, several):
    """test_preset's second half: builds and runs `infos`, [(test, (its command, its
    properties))]. `fresh`: the preset was not configured before this call."""
    without = {w for w in (getattr(args, 'without', None) or '').split(',') if w}
    out = [n for n, (_, props) in infos if without & set(test_labels(props))]
    if out:
        print('[skip] labelled %s: %s' % (' or '.join(sorted(without)), ', '.join(out)))
        infos = [i for i in infos if i[0] not in out]
        if several is not None:
            several[:] = [n for n in several if n not in out]
        if not infos:
            print('[skip] no test of %s is left' % preset)
            return 0 if several is not None else 1
    if without and not out:
        print('[note] --without %s: no test here has such a label, all run' % ','.join(
            sorted(without)))
    build_dir = os.path.join(ROOT, 'build', preset)
    if getattr(args, 'stack', None):
        scripts = [n for n, (command, _) in infos
                   if not small_stack.command(command, build_dir, args.stack)]
        infos = [i for i in infos if i[0] not in scripts]
        if scripts:
            print('[%s] %d of %d not run with --stack, which is for a test that is a program, or '
                  'an example\'s: a script starts these: %s' % (
                      'skip' if infos else 'FAIL', len(scripts), len(scripts) + len(infos),
                      ', '.join(scripts)))
        if not infos:
            return 1
    per_test = {}
    for name, (command, props) in infos:
        try:
            per_test[name] = test_build_targets(command, props, build_dir)
        except ValueError as e:
            print('[FAIL] ' + str(e))
            return 1
    whole_tree = any(t is None for t in per_test.values())
    targets = set().union(*(t for t in per_test.values() if t is not None))
    priced = getattr(args, 'dependents', None) or getattr(args, 'users', None)
    too_long = priced and dependents_too_long(args, preset, list(per_test))
    if getattr(args, 'plan', False):
        # A dry run for each of hundreds takes minutes: for these two the price is the plan.
        return 0 if priced else print_plan(build_dir, per_test)
    if too_long:
        return DID_NOT_RUN
    record_result(None, None, None, None, None, None)  # the tree's state, while it builds
    if whole_tree or targets:
        steps = planned_steps(build_dir, None if whole_tree else targets)
        if not may_build(preset, per_test, fresh, getattr(args, 'full', False), steps):
            return DID_NOT_RUN
        with preset_runs.room.build(steps):
            if not build(preset, [] if whole_tree else sorted(targets),
                         *([True] if getattr(args, 'keep_going', False) else [])):
                return 1
    repeat, most = getattr(args, 'repeat', None), test_jobs.jobs(getattr(args, 'jobs', None))
    if repeat:
        return worst([repeat_one_test(args, preset, build_dir, name, command, props)
                      for name, (command, props) in infos])
    args.passed = {}  # {test: its seconds}, by tell_test
    record_result(preset, None, whole_tree or targets, None, None, None)  # what they read
    if most > 1 and len(infos) > 1 or preset_runs.room.shared:
        statuses = test_jobs.run_all(
            build_dir, infos, most,
            lambda t: started(args, preset, build_dir, t[0], *t[1]),
            lambda t, ran: tell_test(args, preset, t[0], ran), preset_runs.room)
    else:
        statuses = [run_one_test(args, preset, build_dir, name, command, props)
                    for name, (command, props) in infos]
    if preset == 'linux-gcc' and not without_ctest(args):
        tell_late(preset, args.passed)
    return worst(statuses)


def tell_late(preset, times, own=None):
    """Says which of the tests, {name: seconds on linux-gcc}, will likely run out of their time in
    a standalone build. `own`: the component of all of them, when the caller knows it."""
    def properties(names):
        given = {n: props for n, (_, props) in ctest_infos(preset, names).items()}
        tree = os.path.join(ROOT, 'build', preset, 'vtr')
        # Only a library or driver has such a build.
        return {n: p for n, p in given.items() if (component_dir(own or os.path.relpath(
            p.get('WORKING_DIRECTORY') or ROOT, tree).split(os.sep)[0]) or '').startswith(
                ('libraries/', 'hal/'))}
    said = standalone_late.note(standalone_late.late(times, properties, ROOT))
    if said:
        print('    ' * bool(own) + said)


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
    together (steps tests share count once), from `ninja -n`. 1 when a dry run fails."""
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
    """(command, environment or None, directory or None, seconds it may take) of a run of ctest
    test NAME; None after saying that FILTER does not apply to it."""
    exe = command[0] if command else ''
    is_binary = exe.startswith(build_dir + os.sep) and not exe.endswith('.py')
    limit = float(props.get('TIMEOUT', 600))
    stack = getattr(args, 'stack', None)
    if stack:
        return small_stack.command(command, build_dir, stack) + (
            [args.filter] if args.filter else []), *as_ctest(props), args.timeout or limit
    if args.filter is None:
        # -V: the harness's own summary reaches the log even when the test passes, so
        # cases skipped inside a passing binary are seen. (ctest's --timeout cannot raise a
        # TIMEOUT property, which every vtr_test sets: --timeout here only shortens a run.)
        return (['ctest', '--preset', preset, '-R', '^%s$' % re.escape(name), '-V'], None, None,
                args.timeout or limit * 2)
    if not is_binary:
        print('[FAIL] %s is not a test binary; FILTER only applies to harness tests' % name)
        meant = filter_mistake(preset, name, args.filter)
        if meant:
            print('    ' + meant)
        return None
    return [exe, args.filter], *as_ctest(props), args.timeout or limit


def without_ctest(args):
    """Whether test_command starts the test's program itself."""
    return args.filter is not None or bool(getattr(args, 'stack', None))


def as_ctest(props):
    """(environment, directory) that ctest gives a test with the properties `props`, for a run
    without ctest; None for what stays this process's."""
    pairs = props.get('ENVIRONMENT')
    return (dict(os.environ, **dict(kv.partition('=')[::2] for kv in pairs)) if pairs else None,
            props.get('WORKING_DIRECTORY'))


def run_test(preset, cmd, log, timeout, env=None, cwd=None, keep=True):
    """Every run of a test, once or of --repeat, with ctest or without, so that none passes under
    one command and fails under another: a temporary directory of its own, and a script's prints
    not held back, else they are lost with it when it is ended at its limit. (status, output,
    seconds, what it left in that directory, which stays when it failed and with `keep`)."""
    env, folder = test_tmp.given(preset, env)
    env = dict(os.environ if env is None else env, PYTHONUNBUFFERED='1')
    ran = run(cmd, log, timeout=timeout, env=env, cwd=cwd, memory=True)
    return *ran, test_tmp.left(folder, keep and ran[0] != 0)


def outcome(st, out, direct, skip_status=77):
    """'ok', 'fail' or 'skip' of a test's run. ctest's exit status counts a skipped test, or
    a binary with some cases skipped, as passed: it is not. `direct`: the test ran without
    ctest, so its own status can say that it was skipped."""
    if st == 0 and known_skips.NOT_WHOLE.search(out) or st == skip_status and direct:
        return 'skip'
    # ctest ends with 0 also when it has no such test.
    return 'ok' if st == 0 and 'No tests were found!!!' not in out else 'fail'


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
    ran = started(args, preset, build_dir, name, command, props)
    return 1 if ran is None else tell_test(args, preset, name, ran)


def started(args, preset, build_dir, name, command, props):
    """Runs a test and prints nothing: (status, output, seconds, its log, what it left in the
    temporary directory), or None as test_command."""
    planned = test_command(args, preset, build_dir, name, command, props)
    if planned is None:
        return None
    cmd, env, cwd, timeout = planned
    log = log_path('%s-test-%s' % (preset, name))
    *ran, left = run_test(preset, cmd, log, timeout, env, cwd)
    return *ran, log, left


def told_known_skip(preset, name, what, out, secs):
    """Prints the line of a test that skipped, when this machine is known to skip it for what it
    says (tools/known_skips.json); whether it did."""
    why = known_skips.why(preset, name, out, known_skips.here())
    if why:
        print('[SKIP] %s: SKIPPED, not passed; known on this machine: %s (%.1f s)' % (
            what, why, secs))
        # In the test's words; tools/mutate/oracle.py reads them too.
        print('\n'.join('    ' + l.strip() for l in out.splitlines()
                        if known_skips.REASON.search(l)))
    return bool(why)


def tell_test(args, preset, name, ran):
    """Prints what `started` gave; 0 when the test passed, KNOWN_SKIPS when this machine is known
    to skip it, 1 otherwise."""
    st, out, secs, log, left = ran
    stack = getattr(args, 'stack', None)
    what = 'test %s %s%s%s' % (preset, name,
                               (' "%s"' % args.filter) if args.filter is not None else '',
                               ' with a stack of ' + small_stack.said(stack) if stack else '')
    got = outcome(st, out, without_ctest(args))
    if not without_ctest(args):  # a FILTER's run is part of the test's, --stack's another
        record_result(preset, name, got, st, out, secs)
    if got == 'ok' and getattr(args, 'passed', None) is not None:
        args.passed[name] = secs
    known = got == 'skip' and told_known_skip(preset, name, what, out, secs)
    if not known:
        report_test(args, preset, name, what, got, st, out, secs, log)
    if left:
        print('[note] %s left in the temporary directory: %s' % (what, left))
    if getattr(args, 'show', None):
        show_lines(args.show, out, log)
    return KNOWN_SKIPS if known else int(got != 'ok')


def record_result(preset, name, got, st, out, secs):
    """Into the history of runs (tools/ci/history/); never fails the run. Without a `name`
    it takes the tree's state, or what PRESET's tests read, in the background."""
    try:
        from ci.history import record
    except Exception:  # noqa: BLE001
        return
    record.from_check(ROOT, preset, name, got, st, out, secs)


def report_test(args, preset, name, what, got, st, out, secs, log):
    """run_one_test's status line, with why the test did not pass (`got`: outcome's word)."""
    if got == 'ok':
        s = summary_line(out)
        report(True, what + (': ' + s if s else ''), secs, log)
    elif got == 'fail':
        notes = ended_notes(st, out, without_ctest(args))
        if args.filter is not None and 'no test case ran' in out:
            notes += filter(None, [filter_mistake(preset, name, args.filter)])
        report(False, what, secs, keep_failed(log), notes + test_excerpt(out))
    elif st == 0:
        report(False, what + ': SKIPPED (whole or in part), not passed', secs, log,
               [l.strip() for l in out.splitlines() if SKIP_RX.search(l)][:5])
    else:
        report(False, what + ': every matching case was SKIPPED', secs, log, test_excerpt(out))
    if secs >= SLOW:
        print(slow_note([(secs, '%s %s' % (preset, name))]))


def repeat_one_test(args, preset, build_dir, name, command, props):
    """`test --repeat N`: run_one_test's run N times, one line for all of them
    (tools/repeat_test.py). With --before DIR both sides run the test's command without
    ctest, once with DIR's files and once with the build tree's."""
    planned = test_command(args, preset, build_dir, name, command, props)
    if planned is None:
        return 1
    cmd, env, cwd, timeout = planned
    commands, skip_status, direct = [('', cmd)], 77, args.filter is not None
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
        (env, cwd), direct = as_ctest(props), True
        timeout = args.timeout or float(props.get('TIMEOUT', 600))
        skip_status = int(props.get('SKIP_RETURN_CODE') or 77)
    printed, skips, folders = {}, {}, {}

    def side(label, cmd):
        log = log_path('%s-test-%s%s' % (preset, name, '-' + label if label else ''))

        def once():
            # The first failed run's directory is kept, as a single run's is: a hundred may fail.
            st, out, secs, left = run_test(preset, cmd, log, timeout, env, cwd,
                                           label not in folders)
            if left and st:
                folders.setdefault(label, left)
            printed.setdefault(label, []).append(repeat_test.own_lines(out, direct))
            got = outcome(st, out, direct, skip_status)
            if got == 'skip':
                skips.setdefault(label, []).append(
                    known_skips.why(preset, name, out, known_skips.here()))
            return got, secs, log, ended_notes(st, out, direct) + test_excerpt(out)
        return label, once
    statuses = []
    for label, got, text, failed in repeat_test.repeat(
            [side(*c) for c in commands], args.repeat, args.load or 0,
            lambda log: os.path.relpath(keep_failed(log, most=max(args.repeat, KEEP_FAILED)),
                                        ROOT)):
        # As one run says it, when nothing but known skips kept it from passing.
        ok, whys = got == 'ok', skips.get(label, [])
        known = ', '.join(dict.fromkeys(whys)) if got == 'skip' and all(whys) else None
        statuses.append(0 if ok else KNOWN_SKIPS if known else 1)
        print('[%s] repeat %s %s%s: %s%s' % (
            'ok' if ok else 'SKIP' if known else 'FAIL', preset, name,
            ' (%s)' % label if label else '', text,
            '; known on this machine: ' + known if known else ''))
        for line in failed + repeat_test.differing(printed[label]):
            print('    ' + line)
        if not ok and not known:
            failures.note('repeat %s %s%s' % (preset, name, ' (%s)' % label if label else ''),
                          text)
        if label in folders:
            print('    [note] the first failed run left in its temporary directory: %s' %
                  folders[label])
    return worst(statuses)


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
    return subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp'], cwd=ROOT, capture_output=True,
                          text=True).stdout.split()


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
    """Runs cmd + a few of `units` at a time, VTR_TIDY_JOBS calls at once (default: one for each
    processor that this may use); the outputs go to `log` in the order of `units`. Returns what
    run() does."""
    from concurrent.futures import ThreadPoolExecutor
    jobs = processors.tidy_jobs()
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
    failures.note('source checks', '%d, the first in %s' % (len(fails), fails[0][0]))
    return False


def touched_specs(files):
    """The tracked mutation specs that `files` concern: a spec among them, and one with an
    entry whose `file` is among them (its `from` may no longer be found there)."""
    return spec_tools.touched_specs(files, ROOT)


SPEC_LINES = 60  # that a lint shows of what is wrong with them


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
    # An entry is told whole there, in some five lines.
    report(st == 0, 'mutation specs (%d touched)' % len(specs), secs, log, lines[:SPEC_LINES] + (
        ['(%d more lines in the log)' % (len(lines) - SPEC_LINES)] if len(lines) > SPEC_LINES
        else []))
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


def named_sources(named):
    """The files `named` on the command line of lint, from ROOT or from where it was called, by
    their paths from ROOT; None after saying which is no file of this tree. One that is not there,
    a directory and an absolute path were once linted as nothing, which passed."""
    found, wrong = [], []
    for name in named:
        path = next((p for p in (os.path.join(ROOT, name), os.path.abspath(name))
                     if os.path.isfile(p)), None)
        inside = path and os.path.relpath(os.path.realpath(path), os.path.realpath(ROOT))
        if not path or inside.startswith('..'):
            wrong.append('%s (%s)' % (name, 'outside of this checkout' if path else
                                      'a directory: name its files' if os.path.isdir(name) or
                                      os.path.isdir(os.path.join(ROOT, name)) else 'not there'))
        else:
            found.append(inside)
    if wrong:
        print('[FAIL] lint: no file to lint: %s' % ', '.join(wrong))
        return None
    return found


def guides_of(files):
    """The components whose usage guide may show one of `files`: those with a guide and an example
    among them. [''] when the root README shows one."""
    names = {root.rstrip('/').rsplit('/', 1)[-1] for f in files if '/examples/' in f
             for root in [f.split('/examples/')[0]]
             if os.path.isfile(os.path.join(ROOT, root, 'USAGE.md'))}
    try:
        readme = read_bytes('README.md').decode('utf-8')
    except OSError:
        readme = ''
    return [''] if any('<!-- example: %s' % f in readme for f in files) else sorted(names)


def sync_guides(files):
    """`usage.py sync` for the guides that show one of `files`, which the formatter just rewrote:
    a guide's block is its example's text, and went stale in a gate after such a rewrite. True
    when there is none or each is written."""
    names = guides_of(files)
    if not names:
        return True
    log = log_path('lint-guides')
    # Without a name it writes the root README's blocks too.
    st, out, secs = run([sys.executable, 'tools/usage/usage.py', 'sync', *filter(None, names)],
                        log)
    lines = [l for l in out.splitlines()[1:] if l.strip()]
    report(st == 0, 'usage guides of the reformatted examples (%s)' % (
        ', '.join(filter(None, names)) or 'all, and README.md'), secs, log, lines[-10:])
    for line in lines if st == 0 else ():
        if line.endswith(' is written'):
            print('    ' + line)
    return st == 0


def cmd_lint(args):
    # --changed [REV]: what the branch changed since its merge base with REV (main), as --base.
    base = args.base or getattr(args, 'changed', None)
    if base == 'main':
        base = gate.main_name()  # the later of main and origin/main
    if base and merge_base.git(ROOT, 'merge-base', base, 'HEAD').returncode:
        # git's error would read as "nothing changed", and pass.
        print('[FAIL] lint: %s is no commit that this branch comes from' % base)
        return DID_NOT_RUN
    named = named_sources(args.files)
    if named is None:
        return DID_NOT_RUN
    picked = named or (all_sources() if args.all else changed_files(base))
    if not (picked or base):
        base = gate.main_name()
        print('lint: nothing uncommitted: what the branch changed since %s' % base)
        picked = changed_files(base)
    files = [f for f in picked if f.endswith(('.cpp', '.hpp')) and f.startswith(SOURCE_DIRS)]
    unread = [f for f in named if f not in files and not f.endswith('.py') and
              not source_lint.lintable(f) and not touched_specs([f])]
    if unread:
        print('[skip] lint has no check for: ' + ', '.join(unread))
    if getattr(args, 'tidy_only', False):  # the gate's precheck passed all the rest
        if not files:
            print('[ok] lint: no changed C++ sources')
        return 0 if lint_tidy(files) else 1
    checked = [f for f in picked if source_lint.lintable(f)]
    specs_ok = check_touched_specs(picked)
    specs_ok &= lint_python([f for f in picked if f.endswith('.py')], base)
    if not files:
        if checked and not lint_source(checked) or not specs_ok:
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
        ok &= sync_guides(changed)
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
    return 0 if lint_tidy(files) and ok else 1


EMBED_RX = re.compile(r'^[ \t]*#[ \t]*embed[ \t]+"([^"]+)"', re.M)


def embedded(preset, units):
    """The build products that `units` take in by #embed, as the targets that make them: clang-tidy
    reads them as the compiler does, and a tree in which a DLL was never built failed the lint of
    the source that carries it. Where one is, --embed-dir says in the unit's compile command."""
    wanted = {}
    for unit in units:
        try:
            with open(os.path.join(ROOT, unit), encoding='utf-8', errors='replace') as f:
                text = f.read()
        except OSError:
            continue  # clang-tidy says that it is not there
        names = [n for n in EMBED_RX.findall(text)
                 if not os.path.exists(os.path.join(ROOT, os.path.dirname(unit), n))]
        if names:
            wanted[os.path.join(ROOT, unit)] = names
    if not wanted:
        return []
    tree, found = os.path.join(ROOT, 'build', preset), set()
    with open(os.path.join(tree, 'compile_commands.json'), encoding='utf-8') as f:
        for entry in json.load(f):
            unit = os.path.normpath(os.path.join(entry['directory'], entry['file']))
            names = wanted.get(unit, ())
            for at in re.findall(r'--embed-dir=(\S+)', entry['command']) if names else ():
                found.update(os.path.relpath(os.path.join(at, n), tree) for n in names)
    return sorted(p for p in found if not p.startswith('..'))


def lint_tidy(files):
    """clang-tidy on the translation units of `files`; True when it finds nothing."""
    ok = True
    for preset, units in sorted(tidy_groups(tidy_units(files)).items()):
        if absent_here(preset):
            print('[skip] tidy %s (%d translation units): its headers are not on this machine' %
                  (preset, len(units)))
            continue
        if not ensure_configured(preset):
            return False
        # clang-tidy needs only the compile database, current with the CMake files: no
        # module scanning (cmake/vtr.cmake), so no module map to build first. Regenerating
        # build.ninja reruns CMake when a CMake file changed, and builds nothing else.
        if not build(preset, ['build.ninja']):
            return False
        products = embedded(preset, units)
        if products and not build(preset, products):
            return False
        if not shutil.which('clang-tidy-20'):
            print('[FAIL] tidy: clang-tidy-20 is not installed')
            return False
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
    return ok


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_turn  # noqa: E402  one ninja at a time in a build directory
import registry  # noqa: E402  cmake/registry.json
import cmake_tests  # noqa: E402  test names without a configure
import own_tests  # noqa: E402  which tests are a component's
if __name__ == '__main__':  # gate.py imports `check`: that is this module, not a copy
    sys.modules['check'] = sys.modules['__main__']
import gate  # noqa: E402  `gate` and `precheck`
import gate_price  # noqa: E402  the time for the end of a batch
import gate_reach  # noqa: E402  what ninja builds in one component's directory
import listing  # noqa: E402  `list`
import preset_cache  # noqa: E402  whether a build folder holds what its preset gives
import disk  # noqa: E402  how much room it has
import merge_base  # noqa: E402  the commit a branch left main at
import once  # noqa: E402  an option given twice
import preset_runs  # noqa: E402  the presets of `test -p A,B` beside each other
import processors  # noqa: E402  how many this may use
import reach  # noqa: E402  what a header change reaches
import ctest_out  # noqa: E402  the tests that ctest lists as failed, and why
import failures  # noqa: E402  the last line of a failed `test` or `gate`
import known_skips  # noqa: E402  the tests that this machine cannot run
import memory_use  # noqa: E402 a run's peak resident size, kills for memory
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lint'))
import small_stack  # noqa: E402  `test --stack`
import standalone_late  # noqa: E402  tests that run out of their time there
import source_lint  # noqa: E402  the source checks, size rule included (tools/lint/)
import py_lint  # noqa: E402  the Python checks (tools/lint/)
import repeat_test  # noqa: E402  `test --repeat`
import test_jobs  # noqa: E402  several tests at a time
import test_tmp  # noqa: E402  a temporary directory for each test
import rewrap  # noqa: E402  the comment refill lint names (tools/lint/)
from mutate import contain  # noqa: E402  a run that leaves no process behind (tools/mutate/)
from mutate import spec as spec_tools  # noqa: E402  mutation specs (the package tools/mutate/)

LIBRARY_AREAS = registry.AREAS  # decisions 0024, 0031, 0033
HAL_BACKENDS = registry.HAL_BACKENDS  # decision 0025: hal/<backend>/<name>, or hal/<name>
# Directories whose components are libraries (gated, built standalone).
COMPONENT_TOPS = tuple('libraries/' + a for a in LIBRARY_AREAS) + tuple(
    'hal/' + b for b in HAL_BACKENDS) + ('hal',)


def component_dir(name, root=ROOT):
    for top in COMPONENT_TOPS + registry.APPLICATION_TOPS:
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


def component_tests(preset, name, build_first=True, leave=None, left_out=None):
    """The component's tests on `preset`, [(name, binary, targets)], and whether every one of
    them is built: those that are its own (tools/own_tests.py), and those of others that run a
    binary of its directory. The binary is None for a test without one there (a script, a check
    that something does not compile); `targets` are those its labels name. A QEMU test runs a
    script; its image (an argument) is the binary, without the extension. ctest names a test's
    binary only once it exists, so in a freshly configured build directory the component's
    directory is built first (the test then shows only its working directory). `leave(test, its
    command, its properties)` gives the reason to leave a test out, or None: those go to the
    dictionary `left_out`, {name: reason}, and so does one that names no target to build."""
    left_out = {} if left_out is None else left_out
    left_out.clear()
    p = subprocess.run(['ctest', '--preset', preset, '--show-only=json-v1'], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0:
        return [], False
    build_dir = os.path.join(ROOT, 'build', preset)
    prefix = os.path.join(build_dir, 'vtr', name) + os.sep
    listed = [t for t in json.loads(p.stdout).get('tests', []) if not disabled(t)]
    cdir = component_dir(name)
    own = component_test_names(preset, name, cdir, [t['name'] for t in listed]) if cdir else []
    if own is None:
        return [], False
    own = set(own)
    found, unbuilt, programs = [], False, None
    for t in listed:
        props = {q['name']: q.get('value') for q in t.get('properties', [])}
        command = t.get('command')
        if not command:
            if build_first and (props.get('WORKING_DIRECTORY', '') + os.sep).startswith(prefix):
                unbuilt = True
                continue
            if t['name'] not in own:
                continue
            # Its program, built elsewhere and not yet, is in ctest's file.
            programs = ctest_file_commands(build_dir) if programs is None else programs
            command = programs.get(t['name'], [])
        binary = gate_binary(command, props, prefix)
        if not binary and t['name'] not in own:
            continue
        targets = test_build_targets(command, props, build_dir)
        why = leave(t['name'], command, props) if leave else None
        if why is None and targets is None and not binary:
            why = 'without a label that says what to build (cmake/README.md, "ctest labels")'
        if why:
            left_out[t['name']] = why
        else:
            found.append((t['name'], binary, sorted(targets) if targets is not None else
                          [os.path.basename(binary)]))
    if not build_first:
        return found, True
    if not found and not left_out and not unbuilt:
        # A component added since this tree was configured: configure, then look again.
        if not configure(preset):
            return found, False
        unbuilt = True
    if unbuilt:
        # A failed build here is a failed gate: the tests it did not build would otherwise
        # drop out of the run unseen, and the gate end with "all steps passed" under a
        # [FAIL] build line (a gate was reported doing so on linux-clang and linux-asan,
        # 2026-12-12). ninja's vtr/NAME/all alone would build the tests and examples of each
        # component that CMake first met below this one, too.
        if not build(preset, gate_reach.of_directory(build_dir, name) or ['vtr/%s/all' % name]):
            return found, False
        return component_tests(preset, name, build_first=False, leave=leave,
                               left_out=left_out)
    return found, True


def hosted_components():
    """The components no freestanding image links: the registry's hosted and native lists,
    and the Windows backends (its windows list also names portable ones)."""
    portable = registry.components('portable')
    return [c for kind in ('hosted', 'native', 'windows') for c in registry.components(kind)
            if c not in portable]


NAMESPACE_RX = re.compile(r'^namespace (vtr(?:::\w+)*)', re.M)


def components():
    """(name, directory, include directories under include/vtr/, namespace) of every
    component: the target is vtr::<name>; the include path and namespace often differ."""
    out = []
    for top in COMPONENT_TOPS + registry.APPLICATION_TOPS:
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


def positive(text):
    value = int(text)
    if value < 1:
        raise ValueError(text)
    return value


def seed_for_one_case(case, env):
    """VTR_SEED makes every sim::search run one seed, which proves nothing of the others, and
    VTR_SEEDS a range in place of its own: they are for the `case` that a person names, and any
    other run goes without, and says so."""
    for name in ('VTR_SEED', 'VTR_SEEDS'):
        if case is None:
            seed = env.pop(name, None)
            if seed is not None:
                print('check.py: %s=%s is not used here, it is for one named case: '
                      '%s=%s tools/check.py test NAME "CASE"' % (name, seed, name, seed),
                      file=sys.stderr)
        elif name in env:  # only what WSLENV names reaches a Windows program
            env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV'), name]))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('-p', '--preset', default='linux-gcc', metavar='PRESET[,PRESET]')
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
    t.add_argument('-p', '--preset', '--presets', metavar='PRESET[,PRESET]',
                   help='several run in turn, one line each; no-os stands for %s (default '
                   'linux-gcc; with --changed linux-gcc,linux-clang)' % ', '.join(NO_OS))
    t.add_argument('--changed', action='store_true',
                   help="every test of the components whose code this branch changed since main's "
                   'merge base, uncommitted files included')
    t.add_argument('--full', action='store_true',
                   help='build the whole tree, however large, for a test that names no build '
                   'target')
    t.add_argument('--repeat', type=positive, metavar='N',
                   help='run each test N times: one line with the passes, times and load; '
                   'every failed run is kept')
    t.add_argument('--stack', type=small_stack.size, metavar='SIZE',
                   help="run each test's program with a stack of SIZE (256K, 1M) in place of "
                   '8M: one that nests tasks or recurses too deep ends with SIGSEGV')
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
    t.add_argument('--users', metavar='A,B',
                   help='the tests of the twins, hosts and images that these components are in, as '
                   '`list --users` picks them: one of each program, those named for the component '
                   'and those whose script plays its peer; over 20 minutes of them need --yes')
    t.add_argument('--dependents', metavar='A,B',
                   help='the tests of other components that are built from the include/ or src/ of '
                   'these; over 20 minutes of them need --yes')
    t.add_argument('--yes', action='store_true',
                   help='run --users and --dependents also when it likely takes over 20 minutes')
    t.add_argument('--without', metavar='LABEL[,LABEL]',
                   help='leave out, with a [skip] line, the tests with one of these ctest labels')
    t.add_argument('-j', '--jobs', type=positive, metavar='N',
                   help='how many tests run at a time (default: $CTEST_PARALLEL_LEVEL, else '
                   '$CMAKE_BUILD_PARALLEL_LEVEL, else %d or the processors when fewer)'
                   % test_jobs.MOST)
    t.add_argument('-k', '--keep-going', action='store_true',
                   help='build on after a compile error and list them all, as `build -k` does '
                   '(the tests of a list run whatever fails)')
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
                   help='run every step whatever fails, but for the checks of seconds that come '
                        'first: without it the gate stops when lint or deps fails and at its '
                        'first failed build, and names the steps that did not run')
    g.add_argument('--slowest', type=positive, metavar='N',
                   help='name the N slowest tests of each preset')
    g.add_argument('--presets', default=None, metavar='PRESET[,PRESET]',
                   help='default linux-gcc,linux-clang,linux-asan, or a platform\'s own; when '
                        'the component has no test there, the others that have one')
    g.add_argument('--base', help='lint files changed since this commit')
    g.add_argument('--no-fix', action='store_true',
                   help='check formatting without rewriting files (CI)')
    g.add_argument('--only', metavar='STEP[,STEP]',
                   help='run only these steps (%s): rerun what failed; `early`: the checks of '
                        'precheck, careless, and the standalone step of what changed'
                   % ', '.join(gate.GATE_STEPS))
    g.add_argument('--standalone', action='store_true',
                   help='run the standalone build even when nothing of the component, nor '
                        "what its configure reads, changed since main's merge base")
    g.add_argument('--again', action='store_true',
                   help='run the tests of a component even when they passed on these same files')
    g.add_argument('--yes', action='store_true', help='run also when it likely takes 20 minutes')
    g.add_argument('--price', action='store_true',
                   help='say what the gate would take and would leave out, and run nothing')
    d = sub.add_parser('done', help='what a finished feature runs, once: ten minutes at most')
    d.add_argument('--plan', action='store_true', help='print the choice and run nothing')
    pre = sub.add_parser('precheck', help='before a gate, in about a minute: what takes seconds '
                         'of what it checks, and the commands for the rest')
    pre.add_argument('component', nargs='?', help='directory name; several separated by commas')
    pre.add_argument('--tree', action='store_true', help='also, or alone without a component, what '
                     'judges the whole tree: indexes, decisions, boards, quoted test cases')
    wa = sub.add_parser('warm', help='build what a gate of these components needs, the presets '
                        'side by side')
    wa.add_argument('component', help='directory name; several separated by commas')
    wa.add_argument('--presets', metavar='PRESET[,PRESET]',
                    help='only these, without the freestanding probe')
    wa.add_argument('--only', metavar='STEP[,STEP]',
                    help='what a gate with the same --only builds: without `probe` no '
                         'freestanding probe, without `tests` no test')
    wa.add_argument('-j', '--jobs', type=positive, metavar='N',
                    help='compile and link jobs of all presets together (default: '
                         '$CMAKE_BUILD_PARALLEL_LEVEL, else the processors)')
    wa.add_argument('--one', help=argparse.SUPPRESS)  # what warm starts for each preset
    wa.add_argument('--probe', action='store_true', help=argparse.SUPPRESS)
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
    ls.add_argument('--users', metavar='NAME',
                    help='the tests of the twins, hosts and images that the component NAME is in, '
                         'as commands to run before its gate (about 20 s)')
    args = once.refuse_two(ap).parse_args()
    seed_for_one_case(args.filter if args.cmd == 'test' else None, os.environ)
    if not shutil.which('cmake'):
        sys.exit('check.py: cmake not found')
    this = sys.modules[__name__]
    if args.cmd in ('build', 'test', 'gate', 'precheck', 'warm', 'done') and not (
            getattr(args, 'plan', False) or getattr(args, 'at', None)):
        from mutate import held
        why = held.refusal(ROOT)
        if why:
            print(why)
            return DID_NOT_RUN
        full = disk.warning(ROOT)
        if full:
            print(full, file=sys.stderr, flush=True)
    return {'build': cmd_build, 'test': cmd_test, 'lint': cmd_lint, 'gate': gate.cmd_gate,
            'includers': lambda a: reach.cmd_includers(a, this),
            'affected-tests': lambda a: reach.cmd_affected_tests(a, this),
            'precheck': gate.gate_checks.cmd_precheck, 'warm': gate.warm.cmd_warm,
            'done': lambda a: __import__('done').cmd_done(a), 'list': listing.cmd_list}[
                args.cmd](args)


if __name__ == '__main__':
    sys.exit(main())
