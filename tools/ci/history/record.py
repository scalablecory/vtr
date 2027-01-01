"""What the runners call to record a result: check.py test (from_check), run.py's ctest
stages (from_junit) and mutate.py (Mutations). Recording never fails a run: a store that is
locked, broken or absent is warned about once on stderr, and the run goes on.

Nothing is recorded when VTR_HISTORY is 0 (mutate.py's oracles run under it: their runs are
of a mutant), in a process that runs unit tests (unittest is loaded) unless VTR_HISTORY_DB
names a store, or outside a git repository. VTR_HISTORY_SOURCE names who records (the
sample sets it); the default is the caller's."""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
import known_skips  # noqa: E402  tools/known_skips.py

from . import snapshot as snapshots  # noqa: E402
from . import store  # noqa: E402

_warned = []


def warn(why):
    if not _warned:
        _warned.append(why)
        sys.stderr.write('history: not recorded (%s); the run goes on\n' % why)


def enabled():
    if os.environ.get('VTR_HISTORY') == '0':
        return False
    return 'unittest' not in sys.modules or bool(os.environ.get('VTR_HISTORY_DB'))


def load1():
    try:
        return round(os.getloadavg()[0], 2)
    except OSError:
        return None


class Recorder:
    """The store and the tree's snapshot of one process, opened at its first result.

    A result gets the fingerprint of what it ran on here and now, and not when somebody asks
    for it: what a test reads and its flags are then those of another build, or of another
    checkout (the store is for all of them), at which the test would count as passed."""

    def __init__(self, root, source):
        self.root, self.source = os.path.abspath(root), source
        self.db = self.snap = self.snap_id = None
        self.failed = False
        self.thread = None
        self.state = None  # fingerprint.State
        self.untold = False  # whether it was said that fingerprint() failed

    def begin(self, preset=None, built=False):
        """Opens the store and takes the snapshot in a thread of its own, which open() then
        waits for: the git commands run while the tests do. With `preset`, whose tests run
        next, it also reads which there are and, when something was `built` for them, from
        what: about 1.5 s for 3,000 tests."""
        import threading
        before = self.thread

        def work():
            if before is not None:
                before.join()
            if self.opened() and preset:
                self.read(preset, built)
        self.thread = threading.Thread(target=work, daemon=True)
        self.thread.start()

    def read(self, preset, built):
        try:
            tests = self.inputs().again(preset)  # a build may have changed what was read
            if built:
                tests.graph()
        except Exception:  # noqa: BLE001
            pass  # fingerprint() meets it again, and says so

    def inputs(self):
        if self.state is None:
            from . import fingerprint
            self.state = fingerprint.State(self.root, snap=self.snap)
        return self.state

    def fingerprint(self, row, entry=None):
        """`row` with the fingerprint of its test, or of its mutation `entry`, at the snapshot and
        the builds of now; '' when it cannot be told. Never null: an older copy of these tools
        fills in what is null, by its own checkout."""
        fp = coarse = None
        try:
            if self.snap is not None:
                state = self.inputs()
                fp, coarse = state.ctest(row['preset'], row['name'], state.current) \
                    if entry is None else state.entry(
                        entry, state.current, *filter(None, [row['preset']]))
        except Exception as e:  # noqa: BLE001
            if not self.untold:
                sys.stderr.write('history: it is not known what the tests read (%s: %s), so they '
                                 'do not count as run at this code\n' % (type(e).__name__, e))
            self.untold = True
        return dict(row, fingerprint=fp or '', coarse=None if coarse is None else int(coarse))

    def open(self):
        if self.thread is not None:
            self.thread.join()
        return self.opened()

    def opened(self):
        if self.failed:
            return False
        if self.db is None:
            try:
                path = store.default_path(self.root)
                if path is None:
                    self.failed = True  # no repository: nothing to record into
                    return False
                self.snap = snapshots.take(self.root)
                self.db = store.connect(path)
                if self.snap is not None:
                    with store.Write(self.db):
                        self.snap_id = store.snapshot_id(self.db, self.snap.key(),
                                                         self.snap.commit,
                                                         self.snap.dirty_json())
            except (store.Broken, store.sqlite3.Error, OSError) as e:
                self.failed = True
                warn(str(e))
                return False
        return True

    def row(self, entry=None, **kw):
        """A result's row, of a mutation `entry` or of a test."""
        self.open()  # the snapshot first
        out = dict(kw, commit_id=self.snap.commit if self.snap else None,
                   worktree=self.root, load1=load1(), snapshot=self.snap_id,
                   source=os.environ.get('VTR_HISTORY_SOURCE') or self.source)
        out.setdefault('at', time.time())
        return self.fingerprint(out, entry)

    def add(self, rows, entries=()):
        """Adds result rows (row()'s) and mutation entries [(item, spec, entry json)]."""
        if not rows or not self.open():
            return
        try:
            with store.Write(self.db):
                store.add_results(self.db, rows)
                self.db.executemany('INSERT OR REPLACE INTO entries(item, spec, entry) '
                                    'VALUES (?, ?, ?)', list(entries))
        except (store.sqlite3.Error, OSError) as e:
            warn(str(e))


_recorders = {}


def begin(root, preset, source='run.py'):
    """Before tests of `preset` that are built: what they run on, read in the background."""
    try:
        if enabled():
            recorder(root, source).begin(preset, True)
    except Exception as e:  # noqa: BLE001
        warn('%s: %s' % (type(e).__name__, e))


def recorder(root, source):
    if (root, source) not in _recorders:
        _recorders[root, source] = Recorder(root, source)
    return _recorders[root, source]


# ---- ctest results

TIMEOUT_RX = re.compile(r'\*\*\*Timeout|check\.py: timed out after')
CRASH_RX = re.compile(r'\*\*\*Exception|SEGFAULT|Child aborted|Subprocess aborted|'
                      r'check\.py: the test crashed')


def check_outcome(got, status, out):
    """The outcome of check.py's word (`got`: 'ok', 'fail' or 'skip') for a test that ended
    with `status` and printed `out`."""
    if got == 'ok':
        return 'passed'
    if got == 'skip':
        return 'skipped'
    if status == 124 or TIMEOUT_RX.search(out or ''):
        return 'timeout'
    if (status is not None and (status < 0 or 128 < status < 160)) or CRASH_RX.search(
            out or ''):
        return 'crashed'
    return 'failed'


def from_check(root, preset, name, got, status, out, seconds):
    """check.py test's result of one test (its whole run: a FILTER's partial run is not
    passed here). Without a `name` it reads in the background: with no `preset` the files that
    are there, before the build, and then what the tests of `preset` are made from (`got`:
    whether something was built for them)."""
    try:
        if not enabled():
            return
        r = recorder(root, 'check.py')
        if name is None:
            r.begin(preset, bool(got))
            return
        r.add([r.row(kind='ctest', item='%s %s' % (preset, name), preset=preset, name=name,
                     outcome=check_outcome(got, status, out), seconds=round(seconds, 3))])
    except Exception as e:  # noqa: BLE001  recording never fails a run
        warn('%s: %s' % (type(e).__name__, e))


def junit_cases(path):
    """[(name, outcome, seconds)] of a ctest JUnit file; [] when it cannot be read."""
    import xml.etree.ElementTree as ET
    try:
        cases = list(ET.parse(path).getroot().iter('testcase'))
    except (OSError, ET.ParseError):
        return []
    out = []
    for c in cases:
        status, fail = c.get('status'), c.find('failure')
        if status == 'run' and fail is None:
            outcome = 'skipped' if known_skips.junit_skipped(c) else 'passed'
        elif status in ('notrun', 'disabled') or c.find('skipped') is not None:
            outcome = 'skipped'
        else:
            msg = ((fail.get('message') if fail is not None else '') or '') + ' ' + (
                (fail.text if fail is not None else '') or '')
            outcome = 'timeout' if 'Timeout' in msg else 'crashed' if CRASH_RX.search(
                msg) or re.search(r'SegFault|Illegal|Interrupt|Numerical', msg) else 'failed'
        try:
            secs = float(c.get('time'))
        except (TypeError, ValueError):
            secs = None
        out.append((c.get('name'), outcome, secs))
    return out


def from_junit(root, preset, path, pending=(), source='run.py', stopped=()):
    """Records every test case of the JUnit file at `path`; of `pending`, the names ctest
    was given, those it has no case for as not run. `stopped`: names ctest stopped at the
    deadline, which did not fail (not run)."""
    try:
        if not enabled():
            return
        r = recorder(root, source)
        rows, seen = [], set()
        for name, outcome, secs in junit_cases(path):
            seen.add(name)
            if name in stopped:
                outcome = 'notrun'
            rows.append(r.row(kind='ctest', item='%s %s' % (preset, name), preset=preset,
                              name=name, outcome=outcome, seconds=secs))
        rows += [r.row(kind='ctest', item='%s %s' % (preset, n), preset=preset, name=n,
                       outcome='notrun') for n in pending if n not in seen]
        r.add(rows)
    except Exception as e:  # noqa: BLE001
        warn('%s: %s' % (type(e).__name__, e))


# ctest's line for a finished test: `  3/31 Test  #3: color_test .....   Passed    0.29 sec`
CTEST_LINE = re.compile(r'^\s*\d+/\d+ Test\s+#\d+: (\S+) \.*\s*(.*?)\s+([\d.]+) sec\s*$', re.M)


def ctest_word(text):
    """The outcome of the status between a ctest line's dots and its seconds."""
    if text == 'Passed':
        return 'passed'
    if 'Skipped' in text or 'Disabled' in text:
        return 'skipped'
    if 'Not Run' in text:
        return 'notrun'
    if 'Timeout' in text:
        return 'timeout'
    if re.search(r'Exception|aborted|killed|terminated|SegFault|SEGFAULT', text):
        return 'crashed'
    return 'failed'


def ctest_cases(out):
    """[(name, outcome, seconds)] of the finished tests in ctest's output `out`."""
    return [(m.group(1), ctest_word(m.group(2)), float(m.group(3)))
            for m in CTEST_LINE.finditer(out or '')]


def from_ctest_output(root, preset, out, source='run.py'):
    """Records each test that ctest's output `out` says finished."""
    try:
        if not enabled():
            return
        r = recorder(root, source)
        r.add([r.row(kind='ctest', item='%s %s' % (preset, name), preset=preset, name=name,
                     outcome=outcome, seconds=secs) for name, outcome, secs in ctest_cases(out)])
    except Exception as e:  # noqa: BLE001
        warn('%s: %s' % (type(e).__name__, e))


# ---- mutation verdicts

def entry_label(m):
    first = (m.get('from') or '').strip().splitlines()
    return '%s: %s' % (m.get('file'), (first[0] if first else '')[:60])


class Mutations:
    """mutate.py's verdicts as its verdicts.Book gets them. `key(m)` is the entry's key
    (proven.Proofs.key) and `digest(m)` the proof's digest of its code, or None."""

    def __init__(self, root, preset, key, digest):
        self.root, self.preset, self.key, self.digest = root, preset, key, digest
        self.recorder = None
        try:
            if enabled():
                self.recorder = recorder(root, 'mutate')
                # The snapshot now, before any mutant is written.
                self.recorder.open()
        except Exception as e:  # noqa: BLE001
            warn('%s: %s' % (type(e).__name__, e))

    def add(self, m, spec, verdict, seconds):
        if self.recorder is None:
            return
        try:
            import json
            item = self.key(m)
            r = self.recorder
            r.add([r.row(m, kind='mutation', item=item, preset=m.get('preset') or (
                None if m.get('cmd') else self.preset), name=entry_label(m), outcome=verdict,
                         seconds=None if seconds is None else round(seconds, 2),
                         proven=self.digest(m))],
                [(item, spec, json.dumps(m, sort_keys=True))])
        except Exception as e:  # noqa: BLE001
            warn('%s: %s' % (type(e).__name__, e))
