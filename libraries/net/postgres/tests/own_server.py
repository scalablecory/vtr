"""A PostgreSQL 16 for one test alone, on 127.0.0.1, for the examples and postgres_peer_test: with
the benchmark suite's programs (benchmarks/suite/database.py), and nothing of its data.

Its files are in a temporary folder of this process, its port is a free one, and both go with the
process, however it ends. So any number of tests may each have theirs, and none waits for another.
"""
import contextlib
import os
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../..')
sys.path[:0] = [os.path.join(ROOT, 'benchmarks/suite'), os.path.join(ROOT, 'tools/netns')]


@contextlib.contextmanager
def own_server():
    """Gives it, with the user, password and database `shop`. Ends the program with 77, skipped,
    where PostgreSQL is not there; one that is there and does not start is a failure."""
    try:
        import database
        import run_dir
        database.Databases()
    except ImportError as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)
    except database.Missing as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)

    class Own(database.Databases):
        def __init__(self):
            # Nothing here has to outlive a power cut.
            super().__init__({'fsync': 'off', 'shared_buffers': '32MB', 'max_wal_size': '256MB'})
            # Not in TMPDIR, which is on Windows' disk in its presets: nobody can be kept out of a
            # folder there, and initdb wants that.
            home = run_dir.make('postgres', base='/tmp')
            self.cluster = os.path.join(home, 'data')
            self.sockets = home  # a short path: a socket's name has 107 characters at most

        def start(self):
            self.run('initdb', '-D', self.cluster, '-L', self.its.share, '-U', database.OWN,
                     '--auth-local=trust', '--auth-host=scram-sha-256', '--no-locale', '-E', 'UTF8',
                     '--no-sync', '--set', 'jit=off')
            for last in (False, False, True):
                try:
                    self.start_postgres()
                    break
                except database.Missing:  # another program took the port meanwhile
                    self.stop_postgres()
                    if last:
                        raise
                    self.postgres = database.free_port()
            self.sql("create role %s login password '%s';\n" % (database.NAME, database.PASSWORD) +
                     'create database %s owner %s;' % (database.NAME, database.NAME), 'postgres')

    with Own() as server:
        yield server
