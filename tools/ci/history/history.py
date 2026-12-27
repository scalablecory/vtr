#!/usr/bin/env python3
"""The history of test and mutation runs (plan/tools.md E30; the owner, 2026-12-26), its
statistics, and a sample: a run of what the history says is most worth running, in a
budget of wall time, builds included.

  history.py stats [--test REGEX] [--preset P] [--mutations] [--length 5m] [--per-day N]
                   [--samples N]
                   every test of the preset (linux-gcc) and every mutation entry: a summary
                   (how many have not run at their current code, the oldest unrun, the
                   flakiest ten, the hours a full run takes, how many samples of LENGTH
                   reach everything and in how many days at N a day, and the longest any
                   item waits: the sampler run on a simulated clock, for at most --samples
                   samples, 300 by default: 47 s for 15,693 entries, fingerprints included); with
                   --test, a line
                   for each item whose name the REGEX finds: runs, passes and failures,
                   the last result and when, whether it ran at its current code, its median
                   seconds, flaky, failed and changed since. --mutations: entries only
  history.py sample LENGTH [--preset P] [--tests-only|--mutations-only] [--seed N]
                   [--dry-run] [--unreached] [--under DIR[,DIR]]
                   (`tools/ci.sh sample`) picks what fits LENGTH (5m, 300s, 1h) as
                   sampler.py says (the longest waiting, the settled, the rest by
                   score.py), prints each pick, its part and why, builds exactly the picks'
                   targets and runs them (check.py test), then the entries (mutate.py,
                   one run a spec), stops at the budget, and prints the verdicts. Exit 1
                   when one failed or a mutant survived, naming them. --dry-run: the
                   picks alone. --unreached: only the tests of the dependents the last
                   outer run did not reach (build/ci-state/runs.json). --under: only the
                   tests and specs under these directories
  history.py import [--dry-run]
                   seeds the store from what this checkout and its worktrees kept:
                   build/ci-state/*.junit.xml, build/ci-logs/build-test_*.log, and
                   build/mutate's proven.json, times.json and verdicts/, and
                   tools/mutate/history.json; each file once

The store is store.py's; results are recorded by check.py test, run.py's ctest stages and
mutate.py (record.py). Fingerprints: fingerprint.py. Exit 2 is a usage error."""
import argparse
import json
import os
import re
import signal
import subprocess
import sys
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(os.path.dirname(HERE))
ROOT = os.path.dirname(TOOLS)
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

from ci.history import fingerprint as fps  # noqa: E402
from ci.history import pack, sampler, score, store  # noqa: E402
from ci.history import snapshot as snapshots  # noqa: E402

DEFAULT_PRESET = 'linux-gcc'
STOP_GRACE = 15  # seconds a stopped check.py or mutate.py has to restore and record


def entry_key(root, m, preset, timeout=None):
    """mutate.py's key of an entry (proven.Proofs.key), which record.py stores."""
    from mutate import proven
    fake = types.SimpleNamespace(tree=types.SimpleNamespace(root=root), preset=preset,
                                 timeout=timeout)
    return proven.Proofs.key(fake, m)


def parse_length(text):
    m = re.fullmatch(r'(\d+(?:\.\d+)?)(s|m|min|h)?', text or '')
    if not m:
        raise ValueError('a length is like 5m, 300s or 1h: %r' % text)
    return float(m.group(1)) * {'s': 1, None: 60, 'm': 60, 'min': 60, 'h': 3600}[m.group(2)]


class Item:
    __slots__ = ('key', 'kind', 'preset', 'name', 'spec', 'index', 'entry', 'facts',
                 'current', 'coarse', 'targets', 'definer')

    def __init__(self, key, kind, preset, name, **kw):
        self.key, self.kind, self.preset, self.name = key, kind, preset, name
        self.spec = kw.get('spec')
        self.index = kw.get('index')
        self.entry = kw.get('entry')
        self.targets = kw.get('targets')
        self.definer = kw.get('definer')
        self.facts = self.current = self.coarse = None


class History:
    """The store `db` over the tree at `root`: its items for `preset`, with their results
    and current fingerprints. `state` stands for fingerprint.State (a test's); `specs` for
    the tracked specs ([path])."""

    def __init__(self, root, db, preset=DEFAULT_PRESET, state=None, specs=None, now=None):
        self.root, self.db, self.preset = root, db, preset
        cache = os.path.dirname(os.path.abspath(store.default_path(root) or
                                                os.path.join(root, 'build', 'x')))
        self.state = state or fps.State(root, cache_dir=cache)
        self.specs = specs
        self.now = time.time() if now is None else now

    # -- the items

    def tests(self, under=None):
        t = self.state.of(self.preset)
        out = []
        for name in t.names():
            command, props, definer = t.info[name]
            d = os.path.relpath(definer, self.root) if definer else None
            if under and not (d and any(d == u or d.startswith(u + '/') for u in under)):
                continue
            out.append(Item('%s %s' % (self.preset, name), 'ctest', self.preset, name,
                            targets=fps.build_targets(command, props, t.build_dir),
                            definer=d))
        return out

    def entries(self, under=None):
        if self.specs is None:
            from mutate import spec as specs_
            self.specs = specs_.tracked_specs(self.root)
        out = []
        for spec in self.specs:
            if under and not any(spec.startswith(u + '/') for u in under):
                continue
            try:
                with open(os.path.join(self.root, spec), encoding='utf-8') as f:
                    entries = json.load(f)
            except (OSError, ValueError):
                continue
            for i, m in enumerate(entries):
                if not isinstance(m, dict) or 'file' not in m:
                    continue
                if not m.get('cmd') and (m.get('preset') or self.preset) != self.preset:
                    continue  # another preset's oracle: its sample's
                out.append(Item(entry_key(self.root, m, self.preset), 'mutation',
                                m.get('preset') or (None if m.get('cmd') else self.preset),
                                '%s#%d' % (spec, i), spec=spec, index=i, entry=m))
        return out

    # -- fingerprints

    def resolve(self):
        """Fills the fingerprint of every result that has a snapshot and none yet, at the
        input sets of the tree as it is now ('' when it cannot be told)."""
        rows = self.db.execute(
            'SELECT r.id, r.kind, r.preset, r.name, r.item, s.commit_id, s.dirty, s.key '
            'FROM results r JOIN snapshots s ON r.snapshot = s.id '
            'WHERE r.fingerprint IS NULL ORDER BY s.id').fetchall()
        entries = dict(self.db.execute('SELECT item, entry FROM entries').fetchall())
        updates, blobs, at = [], None, None
        for rid, kind, preset, name, item, commit, dirty, skey in rows:
            if skey != at:
                at = skey
                blobs = self.state.at(snapshots.Snapshot.of_row(commit, dirty))
            fp, coarse = None, None
            if blobs is not None:
                if kind == 'ctest':
                    fp, coarse = self.state.ctest(preset, name, blobs)
                elif item in entries:
                    m = json.loads(entries[item])
                    fp, coarse = self.state.entry(m, blobs, preset or DEFAULT_PRESET)
            updates.append((fp or '', None if coarse is None else int(coarse), rid))
        if updates:
            with store.Write(self.db):
                self.db.executemany('UPDATE results SET fingerprint=?, coarse=? WHERE id=?',
                                    updates)
        self.state.save()
        return len(updates)

    def current(self, items):
        """Sets each item's current fingerprint, from fp_cache at this state when there."""
        key = self.state.key([self.preset])
        cached = {i: (f, c) for i, f, c in self.db.execute(
            'SELECT item, fingerprint, coarse FROM fp_cache WHERE state=?', (key,))}
        new = []
        for it in items:
            if it.key in cached:
                fp, c = cached[it.key]
            else:
                if it.kind == 'ctest':
                    fp, c = self.state.ctest(it.preset, it.name, self.state.current)
                else:
                    fp, c = self.state.entry(it.entry, self.state.current, self.preset)
                new.append((key, it.key, fp, None if c is None else int(c)))
            it.current, it.coarse = fp or None, c
        if new:
            try:
                with store.Write(self.db):
                    self.db.execute('DELETE FROM fp_cache WHERE state != ?', (key,))
                    self.db.executemany('INSERT OR REPLACE INTO fp_cache VALUES (?, ?, ?, ?)',
                                        new)
            except store.sqlite3.Error:
                pass  # a cache: the next call computes it again
        self.state.save()

    def facts(self, items):
        by = {}
        for r in self.db.execute('SELECT item, outcome, at, seconds, fingerprint FROM results '
                                 'ORDER BY at, id'):
            by.setdefault(r[0], []).append({'outcome': r[1], 'at': r[2], 'seconds': r[3],
                                            'fingerprint': r[4] or None})
        seen = dict(self.db.execute('SELECT item, at FROM seen'))
        new = [(it.key, self.now) for it in items if it.key not in by and it.key not in seen]
        if new:
            try:  # the start of the wait of what has no result yet
                with store.Write(self.db):
                    self.db.executemany('INSERT OR IGNORE INTO seen VALUES (?, ?)', new)
            except store.sqlite3.Error:
                pass  # its wait starts again at the next call
        for it in items:
            it.facts = score.Facts(by.get(it.key, []), it.current, self.now,
                                   seen.get(it.key, self.now))

    def load(self, kinds=('ctest', 'mutation'), under=None):
        items = (self.tests(under) if 'ctest' in kinds else []) + (
            self.entries(under) if 'mutation' in kinds else [])
        self.resolve()
        self.current(items)
        self.facts(items)
        return items

    # -- what each costs

    def work(self, items):
        """{key: ({step: seconds}, [run seconds])} of `items` (pack.py)."""
        from mutate import apply, estimate, times
        tests = self.state.of(self.preset)
        ref = None
        if not tests.configured and self.preset != DEFAULT_PRESET:
            ref = pack.Builds(self.state.of(DEFAULT_PRESET))
        builds = pack.Builds(tests, ref)
        ctest_means = pack.cost.test_costs(tests.build_dir)
        medians = [it.facts.median for it in items if it.kind == 'ctest' and it.facts.median]
        preset_median = sorted(medians)[len(medians) // 2] if medians else None
        out, memo = {}, {}
        costs = None
        for it in items:
            if it.kind == 'ctest':
                steps = builds.steps(it.targets)
                secs = pack.run_seconds(it.facts.median, ctest_means.get(it.name),
                                        preset_median)
                out[it.key] = (dict(steps), [secs])
                continue
            if costs is None:
                costs = estimate.Costs(times.known(apply.Tree(self.root)), self.preset, None,
                                       self.root)
            m, steps = it.entry, {}
            jobs = pack.cost.JOBS
            oracle = times.oracle_name(m, self.preset)
            # Costs reads every recorded time for each call: once an oracle and a file.
            if oracle not in memo:
                memo[oracle] = (mid(costs.range('mutant', m)[0]), mid(costs.range(
                    'run', m)[0]) + mid(costs.rebuild(m)[0]), mid(costs.tool([m], None)))
            if ('compile', m['file']) not in memo:
                memo['compile', m['file']] = mid(costs.compile(m))
            mutant, baseline, tool = memo[oracle]
            mutant = it.facts.median if it.facts.median else mutant
            steps['mutant %s' % it.key] = (mutant + memo['compile', m['file']]) * jobs
            steps['mutate %s' % it.spec] = tool * jobs
            steps['baseline %s' % oracle] = baseline * jobs
            if not m.get('cmd'):
                for name in m['test'].split(','):
                    info = tests.info.get(name)
                    if info:
                        steps.update(builds.steps(fps.build_targets(info[0], info[1],
                                                                    tests.build_dir)))
            out[it.key] = (steps, [])
        return out


def mid(r):
    return (r[0] + r[1]) / 2


# ---- stats

def ago(seconds):
    if seconds is None:
        return 'never'
    d = seconds / 86400
    return '%.0f min ago' % (seconds / 60) if d < 1 / 24 else '%.1f h ago' % (
        seconds / 3600) if d < 2 else '%.0f d ago' % d


ROTATION_CAP = 300  # samples stats simulates by default (25 days at 12 a day)


def rotation(h, items, work, budget, per_day, seed=0, cap=ROTATION_CAP):
    """sampler.Rotation of samples of `budget` seconds, `per_day` a day from now, each as
    `plan` would choose it; `work` is h.work(items)."""
    return sampler.rotation([(it.key, it.facts) for it in items], work,
                            budget - pack.dependents.STOP, seed, h.now,
                            score.DAY / max(per_day, 1), cap)


def stats(h, a, out=sys.stdout):
    kinds = ('mutation',) if a.mutations else ('ctest', 'mutation')
    items = h.load(kinds)
    if a.test:
        rx = re.compile(a.test)
        for it in items:
            if not rx.search(it.name):
                continue
            f = it.facts
            out.write('%-60s %4d runs %3d passed %3d failed  last %-9s %-11s  %s  %s%s%s\n'
                      % (it.name[:60], f.runs, f.passes, f.failures,
                         f.last['outcome'] if f.last else '-',
                         ago(h.now - f.last_at if f.last_at else None),
                         'at its code' if f.at_current else 'NOT at its code',
                         'median %.1f s' % f.median if f.median is not None else
                         'no time', '; flaky' if f.flaky else '',
                         '; failed, changed since' if f.fixed else ''))
    budget = parse_length(a.length)
    for kind in kinds:
        these = [it for it in items if it.kind == kind]
        if not these:
            continue
        what = 'tests of %s' % h.preset if kind == 'ctest' else 'mutation entries'
        unrun = [it for it in these if not it.facts.at_current]
        never = [it for it in these if it.facts.runs == 0]
        out.write('history: %s: %d; %d have run, %d never; %d not at their current code '
                  '(%d of them never known)\n' % (
                      what, len(these), len(these) - len(never), len(never), len(unrun),
                      sum(it.current is None for it in unrun)))
        old = [it for it in unrun if it.facts.last_at is not None]
        if old:
            o = min(old, key=lambda it: it.facts.last_at)
            out.write('    oldest unrun at its code: %s (last ran %s)\n' % (
                o.name, ago(h.now - o.facts.last_at)))
        flaky = sorted((it for it in these if it.facts.flaky),
                       key=lambda it: (-min(it.facts.passes, it.facts.failures), it.name))
        if flaky:
            out.write('    flakiest: %s\n' % ', '.join(
                '%s (%d passed, %d failed)' % (it.name, it.facts.passes, it.facts.failures)
                for it in flaky[:10]))
        work = h.work(these)
        whole = pack.predicted([it.key for it in these], work) / pack.dependents.MARGIN
        out.write('    a full run: %.1f h (builds included, each step once, %d jobs)\n'
                  % (whole / 3600, pack.cost.JOBS))
        r = rotation(h, these, work, budget, a.per_day, cap=a.samples)
        names = {it.key: it.name for it in these}
        if r.samples is None:
            line = '    samples of %s that reach every one: more than %d (%.1f days at %d a ' \
                   'day; %d still not run at their code then)' % (
                       a.length, len(r.runs), len(r.runs) / max(a.per_day, 1), a.per_day,
                       r.pending)
        else:
            line = '    samples of %s that reach every one: %d (%.1f days at %d a day)' % (
                a.length, r.samples, r.samples / max(a.per_day, 1), a.per_day)
        if r.longest[1] is not None:
            line += '; the longest wait %.1f days (%s)' % (r.longest[0] / score.DAY,
                                                          names[r.longest[1]])
        if r.unreachable:
            line += '; %d cost more than one sample: %s' % (
                len(r.unreachable), ', '.join(names[k] for k in r.unreachable[:5]))
        out.write(line + '\n')
    return 0


# ---- the sample

def unreached_dirs(root):
    path = os.path.join(root, 'build', 'ci-state', 'runs.json')
    try:
        with open(path) as f:
            return list(((json.load(f).get('last') or {}).get('outer') or {}).get(
                'unreached') or [])
    except (OSError, ValueError, AttributeError):
        return []


def plan(h, items, budget, seed):
    """(picked items in order, sampler.Choice, work) of a sample of `budget` seconds."""
    work = h.work(items)
    by = {it.key: it for it in items}
    ch = sampler.choose([(it.key, it.facts) for it in items], work,
                        budget - pack.dependents.STOP, seed)
    return [by[k] for k in ch.keys()], ch, work


def run_until(cmd, deadline, env, log):
    """Runs `cmd`, its output to `log` and stdout; stops it (SIGTERM, then SIGKILL) at the
    deadline. (status, whether it was stopped)."""
    with open(log, 'a', encoding='utf-8') as f:
        f.write('$ %s\n' % ' '.join(cmd))
        f.flush()
        p = subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=f, stderr=subprocess.STDOUT,
                             start_new_session=True)
        try:
            return p.wait(timeout=max(1, deadline - time.monotonic())), False
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, signal.SIGTERM)
            try:
                p.wait(timeout=STOP_GRACE)
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
                p.wait()
            return p.returncode, True


def sample(h, a, out=sys.stdout):
    began = time.monotonic()
    budget = parse_length(a.length)
    deadline = began + budget
    kinds = ('ctest',) if a.tests_only else ('mutation',) if a.mutations_only else (
        'ctest', 'mutation')
    under = None
    if a.unreached:
        under = unreached_dirs(h.root)
        if not under:
            out.write('sample: the last outer run left no dependent unreached '
                      '(build/ci-state/runs.json): nothing to run\n')
            return 0
    elif a.under:
        under = [d.strip('/') for d in a.under.split(',') if d.strip('/')]
    items = h.load(kinds, under)
    seed = a.seed if a.seed is not None else int(time.time()) // 60
    # The time spent choosing comes out of the budget.
    picks, ch, work = plan(h, items, budget - (time.monotonic() - began), seed)
    share = dict(ch.picks)
    out.write('sample: %s on %s, seed %d: %d of %d items picked, predicted %.0f s\n' % (
        a.length, h.preset, seed, len(picks), len(items),
        pack.dependents.ROUND + pack.predicted([p.key for p in picks], work)))
    for it in picks:
        v, w = score.score(it.facts)
        steps = len([s for s in work[it.key][0] if not s.startswith(('mutant ', 'mutate ',
                                                                      'baseline '))])
        out.write('  pick %-8s %s: %s: %s (score %.1f, %.0f s%s)\n' % (
            'test' if it.kind == 'ctest' else 'entry', it.name, share[it.key], '; '.join(w),
            v, pack.predicted([it.key], work), ', %d build steps' % steps if steps else ''))
    for reason, n in ch.left.items():
        if n:
            out.write('  left out: %d, %s\n' % (n, reason))
    out.flush()
    if a.dry_run or not picks:
        out.write('sample: %d of %d picked; ran nothing (%s)\n' % (
            len(picks), len(items), '--dry-run' if a.dry_run else 'nothing fits'))
        return 0
    started = time.time()
    env = dict(os.environ, VTR_HISTORY_SOURCE='sample')
    log = os.path.join(h.root, 'build', 'ci-logs', 'sample.log')
    os.makedirs(os.path.dirname(log), exist_ok=True)
    open(log, 'w').close()
    stopped = False
    tests = [it for it in picks if it.kind == 'ctest']
    if tests:
        _, stopped = run_until([sys.executable, os.path.join(TOOLS, 'check.py'), 'test',
                                '--full', '-p', h.preset, ','.join(t.name for t in tests)],
                               deadline, env, log)
    by_spec = {}
    for it in picks:
        if it.kind == 'mutation':
            by_spec.setdefault(it.spec, []).append(it.index)
    for spec, indices in by_spec.items():
        if stopped or time.monotonic() > deadline - pack.dependents.STOP:
            stopped = True
            break
        _, stopped = run_until([sys.executable, os.path.join(TOOLS, 'mutate.py'), '--spec',
                                spec, '--only', ','.join(map(str, sorted(indices))), '-p',
                                h.preset, '--yes', '--quiet'], deadline, env, log)
    return verdicts(h, picks, started, time.monotonic() - began, budget, stopped, log, out)


def verdicts(h, picks, started, took, budget, stopped, log, out):
    got = {}
    for item, outcome, secs in h.db.execute(
            'SELECT item, outcome, seconds FROM results WHERE at >= ? AND source = ? '
            'ORDER BY at, id', (started, 'sample')):
        got[item] = (outcome, secs)
    bad, missing = [], []
    for it in picks:
        if it.key not in got:
            missing.append(it)
            out.write('  [not run] %s\n' % it.name)
            continue
        outcome, secs = got[it.key]
        ok = outcome in store.GOOD or outcome in store.NEUTRAL
        out.write('  [%s] %s: %s%s\n' % ('ok' if ok else 'FAIL', it.name, outcome,
                                         ' (%.1f s)' % secs if secs is not None else ''))
        if not ok:
            bad.append('%s (%s)' % (it.name, outcome))
    out.write('sample: %d of %d picks ran in %.0f s of %.0f s%s; log: %s\n' % (
        len(picks) - len(missing), len(picks), took, budget,
        '; stopped at the budget' if stopped else '', os.path.relpath(log, h.root)))
    if bad:
        out.write('sample: FAILED: %s\n' % ', '.join(bad))
        return 1
    return 0


# ---- the command line

class Usage(argparse.ArgumentParser):
    def error(self, message):
        self.print_usage(sys.stderr)
        sys.stderr.write('history.py: %s\n' % message)
        sys.exit(2)


def parse(argv):
    ap = Usage(prog='history.py', description=__doc__.split('\n\n')[0])
    sub = ap.add_subparsers(dest='command', required=True, parser_class=Usage)
    s = sub.add_parser('stats')
    s.add_argument('--test', metavar='REGEX')
    s.add_argument('--preset', default=DEFAULT_PRESET)
    s.add_argument('--mutations', action='store_true')
    s.add_argument('--length', default='5m')
    s.add_argument('--per-day', type=int, default=12)
    s.add_argument('--samples', type=int, default=ROTATION_CAP)
    p = sub.add_parser('sample')
    p.add_argument('length')
    p.add_argument('--preset', default=DEFAULT_PRESET)
    only = p.add_mutually_exclusive_group()
    only.add_argument('--tests-only', action='store_true')
    only.add_argument('--mutations-only', action='store_true')
    p.add_argument('--seed', type=int)
    p.add_argument('--dry-run', action='store_true')
    where = p.add_mutually_exclusive_group()
    where.add_argument('--unreached', action='store_true')
    where.add_argument('--under', metavar='DIR[,DIR]')
    i = sub.add_parser('import')
    i.add_argument('--dry-run', action='store_true')
    a = ap.parse_args(argv)
    for name in ('length',):
        if getattr(a, name, None) is not None:
            try:
                parse_length(getattr(a, name))
            except ValueError as e:
                ap.error(str(e))
    return a


def main(argv=None, root=ROOT, out=sys.stdout):
    a = parse(sys.argv[1:] if argv is None else argv)
    path = store.default_path(root)
    if path is None:
        out.write('history: %s is in no git repository: no store\n' % root)
        return 2
    try:
        db = store.connect(path)
    except store.Broken as e:
        out.write('history: the store is broken: %s\n' % e)
        return 1
    if a.command == 'import':
        from ci.history import importer
        return importer.main(root, db, a.dry_run, out)
    h = History(root, db, a.preset)
    return stats(h, a, out) if a.command == 'stats' else sample(h, a, out)


if __name__ == '__main__':
    sys.exit(main())
