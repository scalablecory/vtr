"""The `tests` step of tools/merge.py, whose docstring says what it does: which tests a merge
needs, those that a gate passed already, and the run of the rest."""
from concurrent.futures import ThreadPoolExecutor
import fcntl
import os
import re
import shlex
import signal
import subprocess
import threading
import time

import check  # the component of a name
import cmake_tests  # a preset's tests, without a configure
import gate  # the component of a file
import gate_record  # what a gate passed
import known_skips
import merge_cost
from merge_state import (GOOD, MAIN, REFUSED, base_of, changed, code_of, content, load, out, save,
                         say, state_path)
from mutate import proven
import registry
from tidy_profiles import absent_here

# The presets a merge is tested on, started in this order; linux-gcc is the outer tier's.
PRESETS = 'windows-clang,linux-clang,linux-asan,linux-aarch64'
# How many tests of other components a name may be in before it says too little.
MANY = 40


def tests_of(preset, dirs, name, directory, notes):
    """(the options of `check.py test`, the tests) of a component; `dirs`: cmake_tests.test_dirs
    of the preset."""
    word = name.replace('-', '_')
    own = {t for t, d in dirs.items() if (d + '/').startswith(directory + '/')}
    hits = {t for t in dirs if word.lower() in t.lower()}
    options = ['--like', word] if hits else []
    if len(hits - own) > MANY:
        notes.append('[note] %s: "%s" is in %d tests of others, too many to mean it: '
                     'only its own %d run' % (preset, word, len(hits - own), len(own)))
        options, hits = [], set()
    if own - hits:
        options += ['--component-set', name]
    return options, own | hits


def plan_tests(root, components, words, presets, every=False):
    """([(preset, word, the options of `check.py test`, its tests)], lines to say).
    `components`: {name: directory}. `every`: an application too on each of the presets, with
    all its tests."""
    commands, notes = [], []
    dirs = {p: cmake_tests.test_dirs(p, root) for p in presets}
    left_out = merge_cost.labelled(root)
    met, runs = set(), {}  # {(preset, component): (options, tests)}
    for name, directory in components.items():
        found = {p: tests_of(p, dirs[p], name, directory, notes) for p in presets}
        found = {p: r for p, r in found.items() if r[1]}
        met.update([name] if found else [])
        if found and not every and directory.startswith(merge_cost.APPLICATIONS):
            one, lines = merge_cost.application(name, found, left_out)
            found = {one[0]: one[1:]} if one else {}
            notes += lines
        runs.update({(p, name): r for p, r in found.items()})
    for preset in presets:
        here = []  # [(word, options, its tests)]
        for word in words:
            here.append((word, ['--like', word],
                         {t for t in dirs[preset] if word.lower() in t.lower()}))
            met.update([word] if here[-1][2] else [])
        here += [(name.replace('-', '_'), *runs.get((preset, name), ([], set())))
                 for name in components]
        # `json` runs what `web_json` would: the smallest go first.
        for one in sorted(here, key=lambda c: len(c[2])):
            if one[2] <= set().union(*(c[2] for c in here if c is not one)):
                here.remove(one)
        commands += [(preset, word, options, chosen) for word, options, chosen in here]
    for name in [*components, *words]:
        if name not in met:
            notes.append('[note] %s: no test on %s' % (name, ', '.join(presets)))
    return commands, list(dict.fromkeys(notes))


def components_of(root):
    """{name: directory} of every component and header set, as the gate has them."""
    found = {}
    for top in (*check.COMPONENT_TOPS, 'platforms', 'examples'):
        base = os.path.join(root, top)
        for name in sorted(os.listdir(base)) if os.path.isdir(base) else ():
            if os.path.isfile(os.path.join(base, name, 'CMakeLists.txt')):
                found[name] = top + '/' + name
    return found | {n: registry.header_set(n)[0] for n in registry.header_sets()}


def split_gated(root, commands, results):
    """(the commands to run, [(command with the tests to leave out, whose gates passed them)]). A
    command that keeps some of its tests names these. `results`: those of this code so far, of
    which a bad one is not taken away by a gate elsewhere."""
    roots = [block.splitlines()[0].removeprefix('worktree ') for block in
             out(root, 'worktree', 'list', '--porcelain').strip().split('\n\n')]
    wanted = {}
    for preset, _, _, chosen in commands:
        wanted.setdefault(preset, set()).update(chosen)
    try:
        tree = gate_record.Tree(root, components_of(root))
        passed = gate_record.gated(tree, wanted, roots)
    except proven.Unreadable:
        return commands, []
    left, done = [], []
    for preset, word, options, chosen in commands:
        bad = results.get(Runner.key((preset, word)), GOOD[0]) not in GOOD
        by = {} if bad else passed.get(preset, {})
        rest = chosen - set(by)
        if rest < chosen:
            had = chosen - rest
            done.append(((preset, word, options, had), sorted({by[t] for t in had})))
            options = ['--skip-missing', ','.join(sorted(rest))]
        if rest:
            left.append((preset, word, options, rest))
    return left, done


def failures(root, preset, text, code, known):
    """(the skips known here, the lines of the failures) in the output of one `check.py test`: of
    a failure its line and those indented below it. A skip is judged by the test's log, which has
    every reason."""
    skips, bad = [], []
    lines = text.splitlines()
    for i, line in enumerate(lines):
        if not line.startswith(('[FAIL]', '[REFUSED]')):
            continue
        why = None
        m = re.match(r'\[FAIL\] test %s (\S+): .*SKIPPED' % re.escape(preset), line)
        log = next((x for x in lines[i + 1:i + 40] if x.startswith('    log: ')), None)
        if m and log:
            try:
                with open(os.path.join(root, log[9:]), errors='replace') as f:
                    why = known_skips.split(preset, f.read(), known)[0].get(m.group(1))
            except OSError:
                pass
        if why:
            skips.append('%s: %s' % (m.group(1), why))
        else:
            bad.append(line)
            for more in lines[i + 1:]:
                if not more.startswith(' '):
                    break
                bad.append(more)
    if code and not skips and not bad:
        bad.append('exit status %d: %s' % (code, lines[-1] if lines else 'no output'))
    return skips, bad


class Runner:
    """Runs the commands of one `tests --run`; `stop` ends those that are running."""

    def __init__(self, root, code, commands, jobs):
        self.root, self.code, self.commands, self.jobs = root, code, commands, jobs
        self.lock, self.running, self.stopped = threading.Lock(), set(), False
        self.known, self.skips = known_skips.here(), []
        self.results = dict(load(root).get('tested', {}).get(code, {}))
        self.results.update({self.key(c): 'not finished' for c in commands})
        self.keep()

    @staticmethod
    def key(command):
        return '%s %s' % command[:2]

    def keep(self):
        save(self.root, 'tested', self.code, self.results)

    def preset(self, preset):
        for c in self.commands:
            if c[0] == preset and not self.stopped:
                self.one(*c)

    def one(self, preset, word, options, chosen):
        log = os.path.join(os.path.dirname(state_path(self.root)), '%s-%s.log' % (preset, word))
        env = dict(os.environ, CMAKE_BUILD_PARALLEL_LEVEL=str(self.jobs),
                   CTEST_PARALLEL_LEVEL=str(self.jobs))
        begun = time.monotonic()
        with open(log, 'w', encoding='utf-8') as f:
            with self.lock:
                if self.stopped:
                    return
                p = subprocess.Popen(command_line(preset, options), cwd=self.root, stdout=f,
                                     stderr=subprocess.STDOUT, env=env, start_new_session=True)
                self.running.add(p)
            ended = p.wait()
        with self.lock:
            self.running.discard(p)
            if self.stopped:
                return
            with open(log, encoding='utf-8', errors='replace') as f:
                skips, bad = failures(self.root, preset, f.read(), ended, self.known)
            verdict = 'failed' if bad else 'known skips' if skips else 'passed'
            self.results['%s %s' % (preset, word)] = verdict
            self.keep()
            self.skips += ['%s %s' % (preset, s) for s in skips]
            print('[%s] %s %s: %d tests, %.0f s%s' % (
                'FAIL' if bad else 'ok', preset, word, len(chosen), time.monotonic() - begun,
                '; %d skipped, as known here' % len(skips) if skips else ''), flush=True)
            say(bad, len(bad))
            if bad:
                print('    log: ' + os.path.relpath(log, self.root), flush=True)

    def stop(self):
        with self.lock:
            self.stopped = True
            for p in self.running:
                try:
                    os.killpg(p.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass


def command_line(preset, options):
    return ['nice', 'tools/check.py', 'test', '-p', preset, *options]


def hold(root, presets):
    """Locks the presets against another `tests --run` in this checkout, which would build in the
    same directory: (the open files, which hold the locks; the presets that another has)."""
    files, taken = [], []
    os.makedirs(os.path.dirname(state_path(root)), exist_ok=True)
    for p in presets:
        f = open(os.path.join(os.path.dirname(state_path(root)), p + '.lock'), 'w')
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            files.append(f)
        except BlockingIOError:
            f.close()
            taken.append(p)
    return files, taken


def tests(root, args):
    presets = list(dict.fromkeys(p for p in (args.preset or PRESETS).split(',') if p))
    for p in filter(absent_here, presets):
        print('[note] %s: its headers are not on this machine, so it is left out' % p)
    presets = [p for p in presets if not absent_here(p)]
    words = [w for w in (args.words or '').split(',') if w]
    components = {}
    if not words:
        found = [gate.component_of(f, root)
                 for f in code_of(changed(root, base_of(root)))]
        components = dict(sorted({f for f in found if f}))
        if not components:
            print('tests: no code of a component differs from %s' % MAIN)
            return 0
        print('%d components differ from %s: %s' % (len(components), MAIN,
                                                    ', '.join(components)))
    commands, notes = plan_tests(root, components, words, presets, every=bool(args.preset))
    for line in notes:
        print(line)
    code = content(root, code=True)
    commands, gated = (commands, []) if args.again else split_gated(
        root, commands, load(root).get('tested', {}).get(code, {}))
    for (preset, word, _, chosen), where in gated:
        print('[gated] %s %s: %d tests passed on these same files in the gate of %s' % (
            preset, word, len(chosen), ', '.join(map(os.path.basename, where))))
    if not args.run:
        for preset, _, options, chosen in commands:
            print('%s  # %d' % (shlex.join(command_line(preset, options)), len(chosen)))
        return 0
    if not commands and not gated:
        return 0
    locks, taken = hold(root, dict.fromkeys(c[0] for c in commands))
    if taken:
        for f in locks:
            f.close()
        print('[REFUSED] another tests --run in this checkout builds %s' % ', '.join(taken))
        return REFUSED
    try:
        for line in merge_cost.estimate(root, commands, args.jobs):
            print(line, flush=True)
        return run_tests(root, code, commands, gated, presets, args.jobs)
    finally:
        for f in locks:
            f.close()


def run_tests(root, code, commands, gated, presets, jobs_each):
    runner = Runner(root, code, commands, jobs_each)
    runner.results = {runner.key(c): 'gated' for c, _ in gated} | runner.results
    runner.keep()
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    with ThreadPoolExecutor(len(presets) or 1) as pool:
        jobs = [pool.submit(runner.preset, p) for p in presets]
        try:
            for job in jobs:
                job.result()
        except KeyboardInterrupt:
            runner.stop()
            print('tests: stopped; what has no result counts as not finished')
            return 1
    mine = [runner.results[runner.key(c)] for c in commands]
    bad = [runner.key(c) for c, r in zip(commands, mine) if r not in GOOD]
    if content(root, code=True) != code:
        save(root, 'tested', code, None)
        print('[FAIL] code changed while the tests ran: run them again')
        return 1
    if runner.skips:
        print('skipped, as known here:')
        say(sorted(set(runner.skips)), len(runner.skips))
    print('tests: %d of %d runs passed%s%s%s' % (
        len(mine) - len(bad), len(mine),
        ', %d of them but for skips known here' % mine.count('known skips')
        if 'known skips' in mine else '',
        ', %d left out as gated' % len(gated) if gated else '',
        '; FAILED: ' + ', '.join(bad) if bad else ''))
    return 1 if bad else 0
