"""The store of every recorded run: one SQLite file for the checkout and all its worktrees,
under git's common directory (`<common dir>/vtr-history/history.db`), or where
VTR_HISTORY_DB says. It is never committed and outlives `build/`. WAL mode; a writer takes
SQLite's write lock (BEGIN IMMEDIATE) and waits at most BUSY seconds for it.

  snapshots  id, key (unique), commit_id, dirty: the tree a run saw, as its commit and the
             blob id of each path that differed from it ({path: blob, or null when
             deleted}, JSON)
  results    id, kind ('ctest' or 'mutation'), item (ctest: 'PRESET NAME'; mutation: the
             entry's key, mutate's proven.Proofs.key), preset, name (the test, or the
             entry's label), outcome (OUTCOMES), seconds, at (Unix time), commit_id,
             worktree, load1, snapshot, fingerprint and coarse (by who records it, at the
             run; '' when it cannot be told), proven (a mutation's digest in mutate's
             proven.py, when the run had one), source (who recorded it: check.py, run.py,
             mutate, sample, import:...), detail. Copies of these tools from before
             fingerprint.VERSION was fp-2 leave the fingerprint null, and fill in every null
             one by the checkout that they run in: no current fingerprint equals one of those
  entries    item, spec, entry: a mutation entry's spec and text (JSON), as last recorded
  imports    source, at: the files import.py has read, so a second import adds nothing
  fp_cache   state, item, fingerprint, coarse: the current fingerprints at one state of
             the tree and its build trees (fingerprint.State.key)
  seen       item, at: when the history first listed an item that had no result, the
             start of its wait (score.Facts.since) until it runs"""
import os
import sqlite3
import subprocess

VERSION = 2  # 2 added `seen`
BUSY = 2.0  # seconds a writer waits for another's lock before it gives up
GOOD = ('passed', 'killed', 'expected')
BAD = ('failed', 'crashed', 'timeout', 'survived', 'unexpected', 'invalid')
NEUTRAL = ('skipped', 'notrun')
OUTCOMES = GOOD + BAD + NEUTRAL

SCHEMA = """
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE IF NOT EXISTS snapshots(id INTEGER PRIMARY KEY, key TEXT UNIQUE NOT NULL,
  commit_id TEXT, dirty TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS results(id INTEGER PRIMARY KEY, kind TEXT NOT NULL,
  item TEXT NOT NULL, preset TEXT, name TEXT, outcome TEXT NOT NULL, seconds REAL,
  at REAL NOT NULL, commit_id TEXT, worktree TEXT, load1 REAL, snapshot INTEGER,
  fingerprint TEXT, coarse INTEGER, proven TEXT, source TEXT NOT NULL, detail TEXT);
CREATE INDEX IF NOT EXISTS results_item ON results(kind, item, at);
CREATE TABLE IF NOT EXISTS entries(item TEXT PRIMARY KEY, spec TEXT, entry TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS imports(source TEXT PRIMARY KEY, at REAL);
CREATE TABLE IF NOT EXISTS fp_cache(state TEXT NOT NULL, item TEXT NOT NULL,
  fingerprint TEXT, coarse INTEGER, PRIMARY KEY(state, item));
CREATE TABLE IF NOT EXISTS seen(item TEXT PRIMARY KEY, at REAL NOT NULL);
"""
COLUMNS = ('kind', 'item', 'preset', 'name', 'outcome', 'seconds', 'at', 'commit_id',
           'worktree', 'load1', 'snapshot', 'fingerprint', 'coarse', 'proven', 'source',
           'detail')


class Broken(Exception):
    """The store cannot be opened, read or written."""


def common_dir(root):
    """git's common directory of the checkout at `root` (absolute), None outside a
    repository. Read from `.git` itself when it can be (a worktree's file names its
    directory, whose `commondir` names the common one), else asked of git."""
    dot = os.path.join(root, '.git')
    try:
        if os.path.isdir(dot):
            return os.path.abspath(dot)
        with open(dot, encoding='utf-8') as f:
            line = f.read().strip()
        if line.startswith('gitdir: '):
            gitdir = os.path.join(root, line[len('gitdir: '):])
            with open(os.path.join(gitdir, 'commondir'), encoding='utf-8') as f:
                return os.path.abspath(os.path.join(gitdir, f.read().strip()))
    except OSError:
        pass
    try:
        p = subprocess.run(['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                           cwd=root, capture_output=True, text=True)
    except OSError:
        return None
    return p.stdout.strip() if p.returncode == 0 and p.stdout.strip() else None


def default_path(root, common=None):
    """VTR_HISTORY_DB, else the file under git's common directory of `root`; None when
    `root` is in no repository."""
    if os.environ.get('VTR_HISTORY_DB'):
        return os.environ['VTR_HISTORY_DB']
    common = common or common_dir(root)
    return os.path.join(common, 'vtr-history', 'history.db') if common else None


def connect(path, busy=BUSY):
    """An open store at `path`, made when it is missing; Broken when it cannot be."""
    try:
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        # Opened in a thread of record.py and used in the main one, never in both at once.
        db = sqlite3.connect(path, timeout=busy, isolation_level=None,
                             check_same_thread=False)
        db.execute('PRAGMA journal_mode=WAL')
        db.execute('PRAGMA synchronous=NORMAL')
        version = db.execute('PRAGMA user_version').fetchone()[0]
        if version > VERSION:
            raise Broken('%s is version %d, this tool knows %d' % (path, version, VERSION))
        if version < VERSION:  # made, or given the tables a later version added
            with Write(db):  # not executescript, which would commit first
                for statement in SCHEMA.split(';'):
                    if statement.strip():
                        db.execute(statement)
                db.execute('PRAGMA user_version=%d' % VERSION)
        return db
    except (sqlite3.Error, OSError) as e:
        raise Broken('%s: %s' % (path, e)) from None


class Write:
    """`with Write(db):` holds the store's write lock for a transaction."""

    def __init__(self, db):
        self.db = db

    def __enter__(self):
        self.db.execute('BEGIN IMMEDIATE')
        return self.db

    def __exit__(self, kind, *_):
        self.db.execute('COMMIT' if kind is None else 'ROLLBACK')
        return False


def snapshot_id(db, key, commit, dirty_json):
    """The id of the snapshot `key`, added when new (inside a Write)."""
    row = db.execute('SELECT id FROM snapshots WHERE key=?', (key,)).fetchone()
    if row:
        return row[0]
    return db.execute('INSERT INTO snapshots(key, commit_id, dirty) VALUES (?, ?, ?)',
                      (key, commit, dirty_json)).lastrowid


def add_results(db, rows):
    """Adds `rows` (dicts with COLUMNS' keys, missing ones null), inside a Write."""
    db.executemany('INSERT INTO results(%s) VALUES (%s)' % (
        ', '.join(COLUMNS), ', '.join('?' * len(COLUMNS))),
        [tuple(r.get(c) for c in COLUMNS) for r in rows])


def results(db, kind=None):
    """Every result as a dict, oldest first; of one kind when given."""
    q = 'SELECT id, %s FROM results' % ', '.join(COLUMNS)
    args = ()
    if kind:
        q, args = q + ' WHERE kind=?', (kind,)
    cur = db.execute(q + ' ORDER BY at, id', args)
    names = ['id'] + list(COLUMNS)
    return [dict(zip(names, r)) for r in cur]
