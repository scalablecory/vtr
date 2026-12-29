"""The tests of others that a change of a component can fail, for `check.py gate`'s step `users`
(tools/header_users.py): it runs the lists that are cheap and names the others, the shortest first,
each with its price and its command (N176). A list of 23 tests that take 16 s was only named once,
in a line of seven, and held the test that failed an hour later.

The lists of a component are those of `check.py list --users`: on each preset the tests of the
programs that it is in, and on its own system those of other libraries that are built from it.

What is cheap: the shortest first, while all of them together likely take SHARE seconds or less, by
the times that this machine recorded of their build steps and tests (tools/merge_cost.py). A preset
that is not configured here has no price, and what was never timed is not cheap. The runs are ended
after STOP seconds, whatever was likely: that is the most that a gate gets slower by. 23 tests of
others that use net-windows were priced at 140 s and took 190 with 3 jobs beside four other
sessions, when none of them was built, and 16 s when all were (2026-12-28).

Some tests are left out of a list that runs, each by its name and with the command:
- one that no checkout on this machine has a time of;
- one labelled `quiet` or `long`, which wants the machine for itself;
- on Windows, which has no network of a test's own, one that may ask a name server (ASKS_NAMES in
  its CMake line), but for ASK_NOBODY; and one with a source that can play a sound or open a window
  (SOUND_OR_WINDOW). Another that stands on `iocp` can let nobody in: it is linked with
  iocp_loopback_only.cpp, which the test windows_programs_guarded checks."""
import collections
import contextlib
import io
import os
import re
import subprocess
import sys
import tempfile
import time

import check
import cmake_tests
import merge_cost
import preset_reach
import processors
from mutate import contain
from mutate import includes
from mutate import times as mutate_times

SHARE = 150  # seconds that all lists together likely take
STOP = 240  # seconds after which they are ended
NAMED = 4  # tests of a list by name
WINDOWS = 'windows-clang'
ALONE = {'quiet', 'long', 'interop-runner'}
# Programs with ASKS_NAMES that were read (2026-12-28) and ask nobody outside themselves. Of the
# first five each gives its client an address, which the system's resolver answers without a
# question; it is made all the same, and that wants the permission. The others' name server and
# servers are in the program, on 127.0.0.1 (web_client_small_web_windows.cpp).
ASK_NOBODY = {'network_bench', 'ntp_keeper_system_test', 'web_client_https_test',
              'web_client_memory_test', 'web_server_system_test', 'fetch', 'trains', 'upload'}
SOUND_OR_WINDOW = re.compile(
    r'\b(?:waveOut\w+|IAudioClient\d?|IAudioRenderClient|(?:snd)?PlaySound[AW]?|'
    r'DirectSoundCreate\w*|XAudio2Create|CreateWindow(?:Ex)?[AW]?|MessageBox(?:Ex)?[AW]?|'
    r'DialogBox\w*|ShellExecute(?:Ex)?[AW]?|SendInput)\b')

# `kind` is the option of `check.py test` that names the list, `count` how many tests it chose from.
List = collections.namedtuple('List', 'component kind preset tests count')


def home(directory):
    """The preset on which the tests of other libraries that use the component run."""
    return WINDOWS if directory.startswith('hal/windows/') else 'linux-gcc'


def command(one):
    return 'tools/check.py test --%s %s -p %s' % (one.kind, one.component, one.preset)


class Reader:
    """What the CMake files and the sources say of each preset's tests, read once."""

    def __init__(self, root):
        self.root, self.known, self.graph, self.shows = root, {}, None, {}

    def of(self, preset):
        if preset not in self.known:
            self.known[preset] = cmake_tests.interpret(preset, self.root)
        return self.known[preset]

    def shows_or_sounds(self, sources):
        """The first of `sources`, or of what they include, that can play a sound or open a
        window."""
        if self.graph is None:
            out = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'],
                                 cwd=self.root, capture_output=True, text=True, check=True).stdout
            self.graph = includes.Includes(self.root, {f for f in out.split('\0') if f})
        for f in sorted(self.graph.closure(set(sources))):
            if f not in self.shows:
                try:
                    with open(os.path.join(self.root, f), encoding='utf-8', errors='replace') as t:
                        self.shows[f] = bool(SOUND_OR_WINDOW.search(t.read()))
                except OSError:
                    self.shows[f] = False
            if self.shows[f]:
                return f
        return None

    def not_here(self, preset, test):
        """Why the step does not run `test`, or None."""
        it = self.of(preset)
        if test not in it.commands:
            return 'its CMake line is not understood'
        wants = ALONE & set(it.labels.get(test, ()))
        if wants:
            return 'labelled ' + ', '.join(sorted(wants))
        if preset != WINDOWS:
            return None
        programs = preset_reach.programs(it, test)
        asks = sorted(programs & it.asks_names - ASK_NOBODY)
        if asks:
            return '%s may ask a name server' % asks[0]
        shows = self.shows_or_sounds(set().union(
            *(preset_reach.sources_of(it, p) for p in programs)))
        return shows and '%s can play a sound or open a window' % shows


class Priced:
    """A List with `price`, (seconds of the build, seconds of the tests), or `why` it has none;
    `run`, the tests that the step may run, and `out`, {why not: the others}."""

    def __init__(self, one, reader, tree, there):
        self.one, self.out, self.run, self.price = one, {}, [], None
        self.why = tree.why
        for test in one.tests:
            why = reader.not_here(one.preset, test) or (
                None if test in tree.costs or test in there else 'never timed on this machine')
            if why:
                self.out.setdefault(why, []).append(test)
            else:
                self.run.append(test)
        if self.why:
            return
        if not self.run:
            self.why = 'none of its tests may run here: ' + '; '.join(sorted(self.out))
            return
        tree.costs = {**there, **tree.costs}
        tree.seen = set()  # a list's own price, whatever another builds
        self.price = tree.run(self.run)

    @property
    def seconds(self):
        return sum(self.price)

    def about(self):
        """`one_qemu, two and 3 more; 9 have net-windows`."""
        tests, count = self.one.tests, self.one.count
        said = ', '.join(tests[:NAMED]) + (
            ' and %d more' % (len(tests) - NAMED) if len(tests) > NAMED else '')
        return said + ('' if count == len(tests) else
                       '; one of each program, %d have %s' % (count, self.one.component))


def priced(lists, root, jobs):
    """The Priced of `lists`."""
    reader, trees, others = Reader(root), {}, mutate_times.worktrees(root)
    out = []
    for one in lists:
        if one.preset not in trees:
            there = {}
            for other in others:
                for test, secs in merge_cost.cost.test_costs(
                        os.path.join(other, 'build', one.preset)).items():
                    there[test] = max(secs, there.get(test, 0))
            trees[one.preset] = merge_cost.Tree(root, one.preset, jobs), there
        out.append(Priced(one, reader, *trees[one.preset]))
    return out


def cheap(all_lists, share=SHARE):
    """Those to run: the shortest first, while all together take `share` seconds or less."""
    chosen, left = [], share
    for p in sorted((p for p in all_lists if p.price), key=lambda p: p.seconds):
        if p.seconds > left:
            break
        left -= p.seconds
        chosen.append(p)
    return chosen


def dependents(name, directory, refresh):
    """(the List of the tests of other libraries that use the component, or None; why it is not
    known). `refresh`: whether to configure a preset again whose CMake files changed."""
    preset = home(directory)
    if not check.configured_here(preset):
        return None, 'it is not configured here'
    if check.manifest_is_old(preset) and not (refresh and check.refreshed(preset)):
        return None, 'CMake files changed since it was configured'
    tests = check.dependents_tests(preset, [name], check.test_names(preset))
    if tests is None:
        return None, 'the reason is above'
    return List(name, 'dependents', preset, sorted(tests), len(tests)), None


def gather(dirs, compositions, root, refresh=True):
    """([List], [(component, preset, why its tests are not known)]) of the components `dirs`,
    {name: directory}; `compositions` is component_users.of."""
    lists, unknown = [], []
    for name, directory in dirs.items():
        found, why = compositions(name, directory, root)
        unknown += [(name, preset, reason) for preset, reason in why]
        lists += [List(name, 'users', preset, tests, count) for preset, tests, count in found]
        one, reason = dependents(name, directory, refresh)
        if reason:
            unknown.append((name, home(directory), reason + '; tools/check.py test --dependents '
                            '%s -p %s' % (name, home(directory))))
        elif one.tests:
            lists.append(one)
    return lists, unknown


def run_command(preset, tests):
    return ['tools/check.py', 'test', '-p', preset, ','.join(tests)]


def run_all(chosen, stop, root):
    """Runs the `chosen` lists, a preset at a time and each test once, in `stop` seconds. (what
    failed, [(preset, tests that ran)], [(preset, tests that were ended or never begun)]); a run
    that failed is printed."""
    by_preset = {}
    for p in chosen:
        by_preset.setdefault(p.one.preset, {}).update(dict.fromkeys(p.run))
    failed, ran, ended = [], [], []
    clock = time.monotonic
    end = clock() + stop
    for preset, tests in by_preset.items():
        cmd = run_command(preset, tests)
        if end - clock() < 1:
            ended.append((preset, list(tests)))
            continue
        with tempfile.TemporaryFile('w+', encoding='utf-8', errors='replace') as out:
            try:
                status = contain.run([sys.executable, *cmd], timeout=end - clock(), cwd=root,
                                     stdout=out, stderr=subprocess.STDOUT).returncode
            except subprocess.TimeoutExpired:
                status = None
            out.seek(0)
            lines = out.read().splitlines()
        # What a run that was ended had already found is a failure all the same.
        if status not in (0, check.KNOWN_SKIPS, None) or any(
                line.startswith('[FAIL]') for line in lines):
            last = next((line.partition('FAILED: ')[2] for line in reversed(lines)
                         if line.startswith('test: FAILED: ')), None)
            failed.append('%s: %s' % (preset, last or next(
                (line for line in lines if line.startswith(('[FAIL]', '[REFUSED]'))),
                'exit status %s' % status)))
            print('\n'.join(line for line in lines if not line.startswith(('[ok]', '[note]'))))
            print('again: ' + ' '.join(cmd))
        elif status is None:
            ended.append((preset, list(tests)))
        else:
            ran.append((preset, list(tests)))
            for line in lines:
                if line.startswith(('[SKIP]', '[skip]')):
                    print('[note] users: %s: %s' % (preset, line))
    return failed, ran, ended


def told(p):
    """The line of a list that did not run."""
    price = 'no price, for %s' % p.why if p.why else 'likely %s%s' % (
        merge_cost.length(p.seconds), ', %s of it to build' % merge_cost.length(p.price[0])
        if p.price[0] >= 1 else '')
    return '[note] users: not run, on %s, %s: %s (%s)' % (
        p.one.preset, price, command(p.one), p.about())


def step(dirs, compositions, root, jobs=None, share=SHARE, stop=STOP):
    """Runs what is cheap and says what is not; the exit status."""
    jobs = jobs or processors.build_jobs()
    lists, unknown = gather(dirs, compositions, root)
    every = priced(lists, root, jobs)
    chosen = cheap(every, share)
    start = time.monotonic()
    failed, ran, ended = run_all(chosen, stop, root)
    if failed:  # the last thing said
        print('test: FAILED: the tests of others that use %s, on %s' % (
            ', '.join(dirs), '; on '.join(failed)))
        return 1
    for name, preset, why in unknown:
        print('[note] users: which tests of %s have %s is not known: %s' % (preset, name, why))
    for preset, tests in ran:
        print('[note] users: passed on %s: %d tests of others that use %s: %s%s' % (
            preset, len(tests), ', '.join(dirs), ', '.join(tests[:NAMED]),
            ' and %d more' % (len(tests) - NAMED) if len(tests) > NAMED else ''))
    for preset, tests in ended:
        print('[note] users: NOT run to the end, for %d s were over: %s' % (
            stop, ' '.join(run_command(preset, tests))))
    for p in chosen:
        for why, tests in sorted(p.out.items()):
            print('[note] users: left out, %s: %s' % (
                why, ' '.join(run_command(p.one.preset, tests))))
    rest = [p for p in every if p not in chosen]
    for p in sorted(rest, key=lambda p: (p.price is None, p.price and p.seconds,
                                         len(p.one.tests))):
        print(told(p))
    tests = sum(len(t) for _, t in ran)
    print('[note] users: %d of %d lists were run in %.0f s, %d tests; a gate runs the shortest '
          'while they likely take %d s together' % (
              len(chosen) - sum(p.one.preset in dict(ended) for p in chosen), len(every),
              time.monotonic() - start, tests, share))
    return 0


def takes(dirs, compositions, root, jobs=None):
    """(likely, at most) seconds of what `step` will run, for --price, which changes no build."""
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        lists, unknown = gather(dirs, compositions, root, refresh=False)
        chosen = cheap(priced(lists, root, jobs or processors.build_jobs()))
    return sum(p.seconds for p in chosen), STOP if chosen or unknown else 0
