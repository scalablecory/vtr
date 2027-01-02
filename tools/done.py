"""`check.py done [--plan]`: what a finished feature runs, once, for all that its branch changed,
committed or not. Ten minutes at most, builds and mutations included (the owner, 2026-12-28;
plan/rules.md, "A finished feature waits 10 minutes at most for its tests").

  1. The tests that failed the last time. Then, side by side and for FRONT seconds at most,
     `merge.py check`, what needs no build and the tool tests that name a changed tool, the test
     cases that matrices quote, and `precheck` of the changed components. Then the sources of
     other components that include a changed header, compiled without being built. Each of these
     four that passed is not made again while the files are the same: the last one while the
     code is, so after a repair of a document too.
  2. Tests that read a changed file, on linux-gcc, in the order of STEPS, the quick ones first in
     each step. A changed file that no test there reads brings in the tests of its component on
     another preset that is configured here.
  3. The branch's mutation entries without a verdict, MUTATIONS seconds at most.
  4. Seeds that never ran, for the tests of a changed component that ran and use sim::search,
     but for those that say that they break rules on purpose (ON_PURPOSE, STORY).

This is `ci.sh sample` with an order of its own: what a test reads, whether it passed at these
inputs, its price, the packing, the stop and the record are those of tools/ci/history/. `sample`
asks of the whole tree what has waited longest, `done` what reads this change.

The ten minutes are the feature's, from finished to pushed. Each run is noted beside the history
with its commit, and a later run on a commit that holds that one, in any worktree, gets what is
left; so does the lead's run after the merge, where the features of several branches add up. It
repeats nothing that passed at the same inputs, nor takes up again what was left out for want of
time, until its inputs change; but a test that failed, or whose own source changed, is never left
out: a run that does not reach it is not finished. A run gets AGAIN seconds at least, for a repair,
and says how far the feature is over. The runs of an amended commit count; those before a rebase
onto a newer origin/main do not.

--plan prints the choice and runs nothing. It ends with 0, 1 for a fault, 3 when something that it
had picked was not reached: then the same command goes on there."""
import collections
import json
import os
import re
import subprocess
import sys
import threading
import time

import check
import gate
import header_users
import merge_state
import processors
from ci.history import history, pack, store
from mutate import spec as specs
from mutate import unproven

GCC = 'linux-gcc'
ELSEWHERE = ('windows-clang', 'wasm', 'kvm-x86_64')
# Seconds.
TOTAL, AGAIN = 600, 180
FRONT, USERS, MUTATIONS, SEEDS = 150, 45, 180, 30
STOP = history.STOP_GRACE  # what is running gets this long to end, inside the ten minutes
PRICED = 150  # tests whose build is priced, the first by their order: 14 s for 200
TRY = 10  # new seeds for a test at first
NOT_FINISHED = 3

# The checks before the tests: {its name: whether it reads code alone}.
USERS_COMPILED = 'users compiled'
BEFORE = {'checks without a build': False, 'quoted test cases': False, 'precheck': False,
          USERS_COMPILED: True}

STEPS = ('failed', 'sizes', 'own', 'killers', 'component', 'users')
MUST = ('failed', 'own')  # without these a feature is not finished
WHAT = {'failed': 'failed the last time', 'sizes': 'budgets and costs', 'own': 'changed tests',
        'killers': 'killed a planted fault in a changed file', 'component': 'of the components',
        'users': 'of users'}
SIZES = re.compile(r'(?:_cost_runs|_frames|_footprint\w*|_name_sizes?)$')
DOCUMENT = re.compile(r'(?:^|[/_-])mutations\.json$|\.md$')
TOOL = re.compile(r'^tools/.*\.py$')
OF_TESTS = re.compile(r'/(?:tests|examples|sim)/')
SEARCH = re.compile(r'\bsim::search\b')
BROKEN_SEED = re.compile(r'runs, and [1-9]\d* broke a rule|in the run of seed')
# A program with one of these breaks its rules with any seeds: a line of a test's source, or of an
# example's expected output.
ON_PURPOSE = re.compile(r'^// Breaks rules on purpose\b', re.M)
STORY = re.compile(r'^seed \d+ breaks the rule\b', re.M)
FAILED = re.compile(r'^\s*\[(?:FAIL|STALE|survived|unexpected|invalid)\]|^test: FAILED', re.I)


# What asks a running server of the benchmark whether it does what its contract says: no test does.
SHOP, SERVERS, SUITE = 'shop', 'benchmarks/suite/servers/', 'benchmarks/suite/'
# Each builds what it asks: an old program passes too.
CONTRACT = ('tools/check.py build -p linux-gcc shop && '
            'python3 benchmarks/suite/conformance.py build/linux-gcc/vtr/shop/shop',
            'python3 benchmarks/suite/suite_all.py FOLDER --only build,contract')


def contracts(code, linked):
    """The commands that ask for the contract what the changed files `code` are in: vtr's server,
    which is made from the files `linked`, another one, or what asks."""
    other = any(f.startswith(SERVERS) and not f.startswith(SERVERS + 'vtr/') or
                os.path.dirname(f) + '/' == SUITE and f.endswith('.py') and
                os.path.basename(f) in ('asking.py', 'conformance.py', 'techempower.py')
                for f in code)
    return [CONTRACT[1]] if other else [CONTRACT[0]] if code & linked else []


# -- the choice

def breaks_on_purpose(root, source):
    """Whether the program of `source` says that it breaks rules with any seeds."""
    output = os.path.join(root, os.path.splitext(source)[0] + '.out')
    return bool(ON_PURPOSE.search(specs.read_text(os.path.join(root, source))) or
                os.path.exists(output) and STORY.search(specs.read_text(output)))


def own_source(item, path):
    """Whether `path` is the source of the test `item` by its name, or its program's. What a test
    reads does not tell: that has every file of its component's tests/."""
    stem, ext = os.path.splitext(os.path.basename(path))
    return ext in ('.cpp', '.py') and bool(OF_TESTS.search('/' + path)) and stem in {
        item.name, *(os.path.basename(t) for t in item.targets or ())}


def step(item, inputs, code, dirs, kills):
    """Which of STEPS the test `item` is of: it reads `inputs`, `code` changed, in the component
    directories `dirs`."""
    ours = any((item.definer or '') == d or (item.definer or '').startswith(d + '/')
               for d in dirs)
    if item.facts.failed_last:
        return 'failed'
    if ours and SIZES.search(item.name):
        return 'sizes'
    if ours and any(own_source(item, f) for f in inputs & code):
        return 'own'
    if kills.get(item.name):
        return 'killers'
    return 'component' if ours else 'users'


def killers(entries, code):
    """The tests that kill one of the mutation `entries` in a file of `code`."""
    found = collections.Counter()
    for m in entries:
        if m.get('file') in code and m.get('test'):
            found.update(m['test'].split(','))
    return found


def order(items, steps):
    """`items` in the order of their step, the quick ones first."""
    return sorted(items, key=lambda it: (STEPS.index(steps[it.key]), it.facts.median or 2.0,
                                         it.name))


def pick(ordered, steps, work, seconds, jobs):
    """(those that fit in `seconds` together, the others). One that would take more than half of
    the time is left to a longer run, but for those of MUST: they are picked whatever they take,
    so a run that does not reach them is not finished."""
    packer, taken, over = pack.Packer(work, jobs), [], []
    for it in ordered:
        fits = it.key in work and pack.predicted([it.key], work, jobs) <= seconds / 2 and \
            packer.fits(it.key, seconds)
        if not fits and steps[it.key] in MUST:
            fits = True
            if it.key in work:
                packer.take(it.key)
        (taken if fits else over).append(it)
    return taken, over


def at_inputs(db):
    """{(key, fingerprint of its inputs): a test's last outcome at them}. history.Facts tells the
    last one of all, which may be another checkout's at other files."""
    return {(item, fp): outcome for item, fp, outcome in db.execute(
        "SELECT item, fingerprint, outcome FROM results WHERE kind = 'ctest' AND "
        "fingerprint <> '' AND outcome <> 'notrun' ORDER BY at, id")}


class Choice:
    """What the ten minutes hold: `picks` and `over`, history.Items; `steps`, {key: its step};
    `passed`, how many tests passed at these inputs already; `kept`, how many an earlier run left
    out; `callers`, how many read of the change only a script of tools/, which has tests of its
    own in tools/tests/ that `merge.py check` runs; `late`, the branch's entries without a
    verdict; `unread`, changed files that no known test reads; `contracts`, contracts()."""

    def __init__(self, root, db, seconds, rows, make=history.History):
        base = merge_state.base_of(root)
        self.code = {f for f in merge_state.changed(root, base) if not DOCUMENT.search(f)}
        found = {gate.component_of(f, root) for f in self.code} - {None}
        self.names = sorted(n for n, _ in found)
        self.dirs = sorted(d for _, d in found)
        self.steps, self.work = {}, {}
        self.passed = self.callers = 0
        self.on_purpose = []
        self.unread = {f for f in self.code if not TOOL.search(f)}
        entries = []
        for s in specs.tracked_specs(root):
            entries += json.loads(specs.read_text(os.path.join(root, s)))
        kills, self.h, due = killers(entries, self.code), {}, []
        for preset in (GCC,) + ELSEWHERE:
            if preset != GCC and not (self.unread and self.dirs and check.configured_here(preset)):
                continue
            state = self.h[GCC].state if self.h else None
            h = self.h[preset] = make(root, db, preset, state)
            due += self.reads(h, kills)
        shop = self.h[GCC].state.of(GCC).target_inputs(SHOP)
        self.contracts = contracts(self.code, shop[0] if shop else set())
        before = {k: fp for r in rows for k, fp in r['left'].items()}
        again = {it.key for it in due if it.current and before.get(it.key) == it.current and
                 self.steps[it.key] not in MUST}
        self.kept = len(again)
        self.due = order([it for it in due if it.key not in again], self.steps)
        priced = self.due[:PRICED] + [  # those of MUST are picked however many there are
            it for it in self.due[PRICED:] if self.steps[it.key] in MUST]
        for preset, h in self.h.items():
            self.work.update(h.work([it for it in priced if it.preset == preset]))
        self.late = [history.Item(history.entry_key(root, m, GCC), 'mutation', GCC,
                                  '%s#%d' % (s, i), spec=s, index=i, entry=m)
                     for s, i, m in self.unjudged(root, base)]
        self.mutations = 0.0
        if self.late:
            h = self.h[GCC]
            h.current(self.late)
            h.facts(self.late)
            self.mutations = min(MUTATIONS, pack.predicted(
                [it.key for it in self.late], h.work(self.late)))  # in seconds times cost.JOBS
        self.fit(seconds)

    def fit(self, seconds):
        """Picks what `seconds` hold beside the mutations and the new seeds."""
        jobs = processors.build_jobs()
        self.for_tests = max(0.0, seconds - self.mutations - SEEDS)
        self.picks, self.over = pick(self.due, self.steps, self.work, self.for_tests, jobs)
        self.likely = pack.predicted([it.key for it in self.picks], self.work, jobs)
        # What waited is due again when its inputs change; what this run left keeps its note.
        self.left = {it.key: it.current for it in self.over if it.current}

    def reads(self, h, kills):
        """The tests of `h` that read the change and did not pass at these inputs."""
        out, read, state = [], set(), h.state.of(h.preset)
        tests = h.load(('ctest',))
        results = at_inputs(h.db)
        for it in tests:
            got = state.inputs(it.name)
            if got is None or not got[0] & self.code:
                continue
            result = results.get((it.key, it.current))
            step_ = 'failed' if result in store.BAD else step(
                it, got[0], self.code, self.dirs, kills)
            if h.preset != GCC and (step_ == 'users' or not got[0] & self.unread):
                continue
            read |= got[0]
            self.steps[it.key] = step_
            if result in store.GOOD:
                self.passed += 1
            elif step_ == 'users' and all(TOOL.search(f) for f in got[0] & self.code):
                self.callers += 1
            else:
                out.append(it)
        self.unread -= read
        return out

    @staticmethod
    def unjudged(root, base):
        entries = {(s, i): m for s, i, m in unproven.branch_entries(root, base)}
        return [(s, i, entries[s, i]) for s, i, _ in unproven.unproven(root, base)[0]]

    def searches(self, root):
        """[(test, its program)] of the picks of a changed component that search over seeds. Those
        that break rules on purpose go to `self.on_purpose`."""
        out = []
        for it in self.picks:
            state = self.h[it.preset].state.of(it.preset)
            if it.preset != GCC or self.steps[it.key] == 'users':
                continue
            own = [f for f in state.inputs(it.name)[0] if own_source(it, f)]
            if not any(SEARCH.search(specs.read_text(os.path.join(root, f))) for f in own):
                continue
            if any(breaks_on_purpose(root, f) for f in own):
                self.on_purpose.append(it.name)
            else:
                out.append((it.name, state.info[it.name][0]))
        return out


def some(names, most=8):
    names = list(names)
    more = ', and %d more' % (len(names) - most) if len(names) > most else ''
    return ', '.join(names[:most]) + more


def minutes(seconds):
    return '%d min %02d s' % divmod(round(seconds), 60)


def tell_choice(c, out):
    out('done: %s: %d files of code changed' % (some(c.names) or 'no component', len(c.code)))
    out('  tests: %d of the %d that read the change and have not passed at it (%d have); likely '
        '%s of %s' % (len(c.picks), len(c.picks) + len(c.over) + c.kept, c.passed,
                      minutes(c.likely), minutes(c.for_tests)))
    for s in STEPS:
        found = [it.name if it.preset == GCC else '%s on %s' % (it.name, it.preset)
                 for it in c.picks if c.steps[it.key] == s]
        if found:
            out('    %3d %s: %s' % (len(found), WHAT[s], some(found)))
    out('  mutation entries of the branch without a verdict: %d, likely %s' % (
        len(c.late), minutes(c.mutations)))


# -- the ten minutes of a feature

def note_path(root):
    return os.path.join(os.path.dirname(store.default_path(root)), 'done.jsonl')


def runs_of(root, path, branch):
    """The noted runs of this feature: on a commit that HEAD holds and origin/main does not, or
    on one of `branch` that neither holds, amended since, after the branch left origin/main."""
    try:
        with open(path, encoding='utf-8') as f:
            rows = [json.loads(line) for line in f if line.strip()]
    except (OSError, ValueError):
        return []
    new = set(merge_state.out(root, 'rev-list', 'HEAD', '^' + merge_state.MAIN).split())
    pushed = set(merge_state.out(root, 'rev-list', merge_state.MAIN).split())
    left = int(merge_state.out(root, 'log', '-1', '--format=%ct', merge_state.base_of(root)))
    return [r for r in rows if r['head'] in new or (
        r['branch'] == branch != 'HEAD' and r['at'] > left and r['head'] not in pushed)]


def allowance(rows, branch):
    """(the seconds of a run after the runs `rows`, those that they took, the seconds of all
    the features in them): one feature for each branch but this one, which may have merged them."""
    spent = sum(r['seconds'] for r in rows)
    total = TOTAL * (len({r['branch'] for r in rows} - {branch}) or 1)
    return min(TOTAL, max(AGAIN, total - spent)), spent, total


def passed_before(rows, tree, code):
    """The checks of BEFORE that passed in one of the noted runs `rows` at the files of now: `tree`
    is the content of all, `code` that of the code. A run of an older done.py noted `front` alone,
    that all four had passed or had nothing to do, and that still says so to one."""
    return {what for what, of_code in BEFORE.items() if any(
        r.get('passed', {}).get(what) == (code if of_code else tree) or
        r['front'] and r['tree'] == tree for r in rows)}


def price_before(known):
    """The seconds that the checks of BEFORE without `known` may take: three run side by side."""
    return FRONT * bool(BEFORE.keys() - known - {USERS_COMPILED}) + \
        USERS * (USERS_COMPILED not in known)


# -- the run

class Run:
    """Runs commands until `end` (time.monotonic) and keeps what they said."""

    def __init__(self, root, end, run_until=history.run_until):
        self.root, self.end, self.run_until = root, end, run_until
        self.failed, self.unreached, self.seedless = [], [], []
        self.logs = os.path.join(root, 'build', 'ci-logs')
        os.makedirs(self.logs, exist_ok=True)

    def left(self):
        return self.end - STOP - time.monotonic()

    def command(self, what, cmd, seconds, env=None):
        """Runs `cmd` for `seconds` at most: (its status or None when it was stopped or had no
        time, what it printed)."""
        log = os.path.join(self.logs, 'done-%s.log' % what.replace(' ', '-'))
        open(log, 'w', encoding='utf-8').close()
        seconds = min(seconds, self.left())
        if seconds < 1:
            return None, ''
        status, stopped = self.run_until(
            cmd, time.monotonic() + seconds,
            dict(os.environ, VTR_HISTORY_SOURCE='done', **(env or {})), log)
        with open(log, encoding='utf-8', errors='replace') as f:
            return None if stopped else status, f.read()

    def script(self, what, cmd, seconds):
        """The same, of a script of tools/ that must pass."""
        status, said = self.command(what, [sys.executable, os.path.join(
            self.root, 'tools', cmd[0]), *cmd[1:]], seconds)
        skips = cmd[:2] == ['check.py', 'test'] and status == check.KNOWN_SKIPS
        status = 0 if skips else status  # the rest passed; what is skipped, this machine lacks
        lines, near = [], 0  # each line of a fault with the two after it, where its reason is
        for line in said.splitlines():
            near = 3 if FAILED.search(line) else near - 1
            if near > 0 and (near == 3 or not line.startswith('[')):
                lines.append(line)
        bad = status or (status is None and lines)  # one that was stopped can have told a fault
        if bad:
            self.failed.append(what)
            print('\n'.join(lines[:20] or said.splitlines()[-5:]))
        elif status is None:
            self.unreached.append(what)
        print('done: %s: %s' % (what, 'FAILED, build/ci-logs/done-%s.log' % what.replace(
            ' ', '-') if bad else 'not finished' if status is None else
            'passed, but %d skipped, for which this machine lacks something' % said.count(
                '[SKIP] test') if skips else 'passed'), flush=True)

    def front(self, names, known):
        """Runs the checks of BEFORE that need no list of sources, side by side, but for those
        of `known`: the names of those that ran."""
        jobs = [('checks without a build', ['merge.py', 'check']),
                ('quoted test cases', ['compliance/compliance.py', 'cases'])]
        if names:
            jobs.append(('precheck', ['check.py', 'precheck', ','.join(names)]))
        jobs = [job for job in jobs if job[0] not in known]
        threads = [threading.Thread(target=self.script, args=(*job, FRONT)) for job in jobs]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        return [what for what, _ in jobs]

    def seeds(self, tests):
        """Seeds that nobody ran for each of the programs `tests`: TRY of them, which tell what a
        seed takes, then as many as its share of the time holds, 300 in all."""
        end, ran = time.monotonic() + SEEDS, {}
        for n, (name, cmd) in enumerate(tests):
            now = time.monotonic()
            until, ran[name], more = now + (end - now) / (len(tests) - n), 0, TRY
            first = 1000 + int(time.time()) // 60 * 1000 % 10**9
            while more >= TRY:
                began, seeds = time.monotonic(), '%d-%d' % (first, first + more - 1)
                status, said = self.command('seeds', cmd, until - began, {'VTR_SEEDS': seeds})
                broken = BROKEN_SEED.search(said)
                if broken:
                    self.failed.append('%s with new seeds' % name)
                    print('[FAIL] %s: VTR_SEEDS=%s: %s' % (name, seeds,
                                                           said[broken.start():][:300]))
                if broken or status is None:
                    break
                ran[name], first, now = ran[name] + more, first + more, time.monotonic()
                more = min(300 - ran[name], int(0.8 * more * (until - now) / (now - began)))
        self.seedless = [name for name, count in ran.items() if not count]
        if any(ran.values()):
            print('done: new seeds: ' + some(
                '%s %d' % (name, count) for name, count in ran.items() if count), flush=True)


def outcomes(db, root, since):
    """{key: the last outcome} of what `done` ran here since the time `since`."""
    return dict(db.execute(
        'SELECT item, outcome FROM results WHERE at >= ? AND source = ? AND worktree = ? '
        'ORDER BY at, id', (since, 'done', os.path.realpath(root))))


def run(root, c, db, r, known):
    """Runs the choice `c`: (the picks and entries that have no result, the checks of BEFORE that
    passed, now or as `known`, and whether none of them is left)."""
    started = time.time()

    def tests(what, wanted, seconds):
        for preset in c.h:
            names = [it.name for it in c.picks if it.preset == preset and wanted(it)]
            if names:
                r.script('%s on %s' % (what, preset), ['check.py', 'test', '-p', preset,
                                                       ','.join(names)], seconds)

    def failed(it):
        return c.steps[it.key] == 'failed'
    tests('failed tests', failed, r.left())  # a repair is for these
    if known:
        print('done: passed before at these files: ' + ', '.join(w for w in BEFORE if w in known))
    ran = r.front(c.names, known)
    if any(f.endswith(('.hpp', '.h')) for f in c.code) and c.names and \
            USERS_COMPILED not in known:
        r.script(USERS_COMPILED, ['header_users.py', ','.join(c.names), '--sources',
                                  '--limit', str(USERS)], USERS + 20)
        ran.append(USERS_COMPILED)
    bad = {what for what in ran if what in r.failed + r.unreached}
    c.fit(r.left())  # what the checks before took is known now
    tests('tests', lambda it: not failed(it), r.left() - min(c.mutations, r.left() / 2))
    by_spec, end = {}, time.monotonic() + MUTATIONS
    for it in c.late:
        by_spec.setdefault(it.spec, []).append(str(it.index))
    for spec, indices in by_spec.items():
        r.script('mutations of %s' % os.path.basename(spec), [
            'mutate.py', '--spec', spec, '--only', ','.join(indices), '--yes', '--quiet'],
            end - time.monotonic())
    if c.picks:
        r.seeds(c.searches(root))
    got = outcomes(db, root, started)
    return ([it for it in c.picks + c.late if got.get(it.key, 'notrun') == 'notrun'],
            known | set(ran) - bad, not bad)


def tell_end(c, r, missing, seconds, spent, total, out=print):
    left = collections.Counter(c.steps[it.key] for it in c.over)
    out('left out: ' + '; '.join(
        ['%d tests (%s)' % (len(c.over), ', '.join('%d %s' % (left[s], WHAT[s]) for s in STEPS
                                                   if left[s]))] * bool(c.over) +
        ['%d tests that an earlier run had left out' % c.kept] * bool(c.kept) +
        ['%d tests that call a changed tool' % c.callers] * bool(c.callers) +
        ['%s, which no known test reads' % some(sorted(c.unread), 4)] * bool(c.unread) +
        ['new seeds of %s, too slow for them' % some(r.seedless)] * bool(r.seedless) +
        ['new seeds of %s, which break rules on purpose' % some(c.on_purpose)] *
        bool(c.on_purpose) +
        ['linux-clang, ASan, the standalone build, fuzzing, old mutation entries']))
    if missing:
        out('not reached: %d of %d picks: %s' % (len(missing), len(c.picks) + len(c.late),
                                                 some(it.name for it in missing)))
    for command in c.contracts:
        out('left to you, since this change can fail it and no test runs it: ' + command)
    unfinished = r.unreached or missing
    out('done: %s in %s%s; the feature has had %s of its %s%s' % (
        'FAILED (%s)' % some(r.failed) if r.failed else 'NOT FINISHED (%s)' % some(
            r.unreached or ['see above']) if unfinished else 'passed', minutes(seconds),
        ', not finished either' if r.failed and unfinished else '', minutes(spent + seconds),
        minutes(total), ', %s OVER' % minutes(spent + seconds - total)
        if spent + seconds > total else ''))
    return 1 if r.failed else NOT_FINISHED if unfinished else 0


def cmd_done(args, root=check.ROOT):
    began = time.monotonic()
    if subprocess.run(['git', 'rev-parse', '--verify', '-q', merge_state.MAIN], cwd=root,
                      capture_output=True).returncode:
        print('[FAIL] done: there is no %s to compare with' % merge_state.MAIN)
        return check.DID_NOT_RUN
    if not (check.refreshed(GCC) if check.configured_here(GCC) else check.configure(GCC)):
        return check.DID_NOT_RUN
    notes, branch = note_path(root), merge_state.out(
        root, 'rev-parse', '--abbrev-ref', 'HEAD').strip()
    rows, tree = runs_of(root, notes, branch), merge_state.content(root)
    seconds, spent, total = allowance(rows, branch)
    code = merge_state.content(root, True)
    known = passed_before(rows, tree, code)
    db = store.connect(store.default_path(root))
    c = Choice(root, db, seconds - (time.monotonic() - began) - STOP - price_before(known), rows)
    tell_choice(c, print)
    if args.plan:
        print('done --plan: ran nothing; a run now has %s, and the choice took %d s of it' % (
            minutes(seconds), time.monotonic() - began))
        return 0
    r = Run(root, began + seconds)
    missing, passed, front = run(root, c, db, r, known)
    took = time.monotonic() - began
    status = tell_end(c, r, missing, took, spent, total)
    with open(notes, 'a', encoding='utf-8') as f:
        f.write(json.dumps({
            'at': time.time(), 'branch': branch, 'seconds': took, 'tree': tree,
            'head': merge_state.out(root, 'rev-parse', 'HEAD').strip(),
            'front': front, 'left': c.left,
            'passed': {what: code if BEFORE[what] else tree for what in passed}}) + '\n')
    if c.code:  # what `merge.py push` asks for
        merge_state.save(root, 'tested', merge_state.content(root, True),
                         {'done': 'passed' if not status else 'failed'}, add=True)
    return status
