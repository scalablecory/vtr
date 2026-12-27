"""`history.py import`: the store seeded from what the checkout and its worktrees kept
before it existed, so the first sample is not blind. Each file is read once (the imports
table holds its path, size and time); a result's source says where it came from:

  import:junit         build/ci-state/PRESET.junit.xml: the last run.py stage of each
                       preset, at the file's time
  import:ctest-log     build/ci-logs/build-test_PRESET.log: the last `ci.sh build-test`
  import:verdicts      build/mutate/verdicts/*.jsonl: each mutate.py run's verdicts and
                       seconds, at the run's start
  import:proven        build/mutate/proven.json: the verdicts proven at their code (a
                       record there that differs is no result), at the file's time
  import:history.json  tools/mutate/history.json: verdicts at a commit, which gives them a
                       snapshot and so a fingerprint

These have no snapshot but the last, so they count as runs and times, not as runs at a
known code. build/mutate/times.json is read where it is (pack.py's prices), not copied."""
import calendar
import json
import os
import re
import subprocess
import time

from . import record
from . import store

PRESET_LOG = re.compile(r'^build-test_(.+)\.log$')
VERDICT_FILE = re.compile(r'^(\d{8}-\d{6})\.(\d{6})\.jsonl$')


def worktrees(root):
    """This checkout and every worktree of its repository (absolute)."""
    p = subprocess.run(['git', 'worktree', 'list', '--porcelain'], cwd=root,
                       capture_output=True, text=True)
    out = [l[9:] for l in p.stdout.splitlines() if l.startswith('worktree ')]
    return list(dict.fromkeys([os.path.realpath(root)] + [os.path.realpath(d) for d in out]))


def files_of(tree):
    """[(kind, path, preset or None)] of what `tree` kept."""
    out = []
    state = os.path.join(tree, 'build', 'ci-state')
    for name in sorted(os.listdir(state)) if os.path.isdir(state) else []:
        if name.endswith('.junit.xml'):
            out.append(('junit', os.path.join(state, name), name[:-len('.junit.xml')]))
    logs = os.path.join(tree, 'build', 'ci-logs')
    for name in sorted(os.listdir(logs)) if os.path.isdir(logs) else []:
        m = PRESET_LOG.match(name)
        if m:
            out.append(('ctest-log', os.path.join(logs, name), m.group(1)))
    verdicts = os.path.join(tree, 'build', 'mutate', 'verdicts')
    for name in sorted(os.listdir(verdicts)) if os.path.isdir(verdicts) else []:
        if VERDICT_FILE.match(name):
            out.append(('verdicts', os.path.join(verdicts, name), None))
    proven = os.path.join(tree, 'build', 'mutate', 'proven.json')
    if os.path.isfile(proven):
        out.append(('proven', proven, None))
    return out


def stamp(path):
    s = os.stat(path)
    return '%s %d %d' % (path, s.st_size, s.st_mtime_ns)


def row(kind, item, preset, name, outcome, seconds, at, tree, source, **kw):
    return dict(kind=kind, item=item, preset=preset, name=name, outcome=outcome,
                seconds=seconds, at=at, worktree=tree, source=source, **kw)


def read_file(root, kind, path, preset, tree):
    """(result rows, entries [(item, spec, json)]) of one kept file."""
    from .history import entry_key
    at = os.stat(path).st_mtime
    rows, entries = [], []
    if kind in ('junit', 'ctest-log'):
        if kind == 'junit':
            cases = record.junit_cases(path)
        else:
            with open(path, encoding='utf-8', errors='replace') as f:
                cases = record.ctest_cases(f.read())
        for name, outcome, secs in cases:
            rows.append(row('ctest', '%s %s' % (preset, name), preset, name, outcome, secs,
                            at, tree, 'import:' + kind))
    elif kind == 'verdicts':
        m = VERDICT_FILE.match(os.path.basename(path))
        start = calendar.timegm(time.strptime(m.group(1), '%Y%m%d-%H%M%S')) + int(
            m.group(2)) / 1e6
        with open(path, encoding='utf-8') as f:
            lines = f.read().split('\n')
        head, n = None, 0
        for line in lines:
            try:
                obj = json.loads(line)
            except ValueError:
                continue
            if head is None:
                if not isinstance(obj, dict) or 'run' not in obj:
                    return [], []
                head = obj
                continue
            if 'verdict' not in obj or not isinstance(obj.get('entry'), dict):
                continue
            e = obj['entry']
            p = head.get('preset') or 'linux-gcc'
            item = entry_key(root, e, p, head.get('timeout'))
            n += 1
            rows.append(row('mutation', item, e.get('preset') or (None if e.get('cmd') else p),
                            record.entry_label(e), obj['verdict'], obj.get('seconds'),
                            start + n * 1e-3, tree, 'import:verdicts'))
            entries.append((item, obj.get('spec'), json.dumps(e, sort_keys=True)))
    elif kind == 'proven':
        with open(path, encoding='utf-8') as f:
            data = json.load(f)
        for key, rec in (data.get('entries') or {}).items():
            if isinstance(rec, dict) and rec.get('verdict') in ('killed', 'expected',
                                                                'survived'):
                rows.append(row('mutation', key, None, None, rec['verdict'], None, at, tree,
                                'import:proven', proven=rec.get('digest')))
    return rows, entries


def history_json(root):
    """(rows, entries, {commit: time}) of tools/mutate/history.json, each verdict matched to
    the entry of its spec as it is now (by file, from and test)."""
    from .history import entry_key
    path = os.path.join(root, 'tools', 'mutate', 'history.json')
    try:
        with open(path, encoding='utf-8') as f:
            recs = json.load(f)
    except (OSError, ValueError):
        return [], [], {}
    specs, rows, entries, when = {}, [], [], {}
    for r in recs:
        spec = r.get('spec')
        if spec not in specs:
            try:
                with open(os.path.join(root, spec), encoding='utf-8') as f:
                    specs[spec] = json.load(f)
            except (OSError, ValueError, TypeError):
                specs[spec] = []
        found = [m for m in specs[spec] if isinstance(m, dict) and m.get('file') == r.get(
            'file') and m.get('from') == r.get('from') and m.get('test') == r.get('test')]
        if len(found) != 1 or not r.get('head'):
            continue
        commit = r['head']
        if commit not in when:
            p = subprocess.run(['git', 'show', '-s', '--format=%H %ct', commit], cwd=root,
                               capture_output=True, text=True)
            when[commit] = tuple(p.stdout.split()) if p.returncode == 0 else None
        if not when[commit]:
            continue
        full, ct = when[commit]
        m = found[0]
        item = entry_key(root, m, 'linux-gcc')
        rows.append(row('mutation', item, m.get('preset') or (None if m.get('cmd') else
                                                              'linux-gcc'),
                        record.entry_label(m), r.get('was'), None, float(ct), root,
                        'import:history.json', commit_id=full))
        entries.append((item, spec, json.dumps(m, sort_keys=True)))
    return rows, entries, when


def main(root, db, dry_run=False, out=None):
    done = {s for (s,) in db.execute('SELECT source FROM imports')}
    counts, all_rows, all_entries, stamps = {}, [], [], []
    for tree in worktrees(root):
        for kind, path, preset in files_of(tree):
            key = stamp(path)
            if key in done:
                continue
            try:
                rows, entries = read_file(root, kind, path, preset, tree)
            except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
                out.write('history: import: %s: unreadable (%s), left out\n' % (path, e))
                continue
            counts[kind] = counts.get(kind, 0) + len(rows)
            all_rows += rows
            all_entries += entries
            stamps.append(key)
    hj = os.path.join(root, 'tools', 'mutate', 'history.json')
    hkey = 'history.json ' + stamp(hj) if os.path.isfile(hj) else None
    if hkey and hkey not in done:
        rows, entries, _ = history_json(root)
        counts['history.json'] = len(rows)
        all_rows += rows
        all_entries += entries
        stamps.append(hkey)
    out.write('history: import: %s%s\n' % (', '.join(
        '%s %d' % kv for kv in sorted(counts.items())) or 'nothing new',
        ' (dry run: nothing written)' if dry_run else ''))
    if dry_run or not stamps:
        return 0
    with store.Write(db):
        for r in all_rows:
            if r.get('commit_id'):  # a commit: a snapshot of it, unchanged
                r['snapshot'] = store.snapshot_id(db, 'commit ' + r['commit_id'],
                                                  r['commit_id'], '{}')
        store.add_results(db, all_rows)
        db.executemany('INSERT OR IGNORE INTO entries(item, spec, entry) VALUES (?, ?, ?)',
                       all_entries)
        db.executemany('INSERT INTO imports(source, at) VALUES (?, ?)',
                       [(s, time.time()) for s in stamps])
    out.write('history: import: %d results from %d files\n' % (len(all_rows), len(stamps)))
    return 0
