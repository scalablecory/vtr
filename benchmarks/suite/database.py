#!/usr/bin/env python3
"""PostgreSQL and memcached for the shop (contract.md), with its data, on 127.0.0.1 alone.

  database.py            # starts both, says how a server reaches them, and ends with Enter

Neither is installed: both are in ~/.local/opt/vtr-bench, or in the folder that VTR_BENCH names
(phase 12r, "For the owner alone", has the files and their checksums). The data are made once and
kept there, in a folder named after what they were made from. Each start has a fresh copy.

Both end with this process, however it ends: the kernel tells them. They run on the processors that
this process may use.
"""
import contextlib
import ctypes
import fcntl
import hashlib
import os
import random
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OWN = 'bench'  # who made the cluster, let in over the socket of this user's own folder alone
NAME = PASSWORD = 'shop'  # of the servers' user, over TCP. As public as the data
PR_SET_PDEATHSIG = 1
PATIENCE = 120  # seconds, for another program that has the databases


class Missing(Exception):
    """A program is not there, or does not start; the text is for a person."""


def folder():
    return os.environ.get('VTR_BENCH') or os.path.expanduser('~/.local/opt/vtr-bench')


def free_port():
    """One for TCP and UDP, which its program takes a few seconds later. Until then no connection of
    another program gets it: the system gives them ports from 32768 up (ip_local_port_range)."""
    while True:
        port = random.randrange(20000, 32768)
        with (contextlib.suppress(OSError), socket.socket() as one,
              socket.socket(type=socket.SOCK_DGRAM) as other):
            one.bind(('127.0.0.1', port))
            other.bind(('127.0.0.1', port))
            return port


def schema():
    """The contract's own text in each of its two parts, so that there is one, and their data."""
    whole = ''
    for part, data in (('contract.md', 'data.sql'), ('techempower.md', 'techempower.sql')):
        with open(os.path.join(HERE, part), encoding='utf-8') as f:
            whole += re.search(r'^## Schema\n+```sql\n(.*?)^```', f.read(), re.M | re.S).group(1)
        with open(os.path.join(HERE, data), encoding='utf-8') as f:
            whole += f.read()
    return whole


def ends_with_us(sig):
    """For a child, before it becomes its program: it gets `sig` when the parent has gone."""
    parent = os.getpid()

    def before():
        ctypes.CDLL(None).prctl(PR_SET_PDEATHSIG, sig)
        if os.getppid() != parent:
            os._exit(1)
    return before


class Databases:
    """Both programs, running from start() to stop(). postgres and memcached are ports. `more` are
    settings of PostgreSQL beside the suite's own."""

    def __init__(self, more=None):
        root = folder()
        self.more = more or {}
        self.libraries = os.path.join(root, 'debs/usr/lib/x86_64-linux-gnu')
        self.programs = os.path.join(root, 'debs/usr/lib/postgresql/16/bin')
        self.share = os.path.join(root, 'debs/usr/share/postgresql/16')
        self.memcached_program = os.path.join(root, 'debs/usr/bin/memcached')
        for program in (os.path.join(self.programs, 'postgres'), self.memcached_program):
            if not os.path.exists(program):
                raise Missing('%s is not there' % program)
        self.sources = schema()
        made_from = hashlib.sha256(self.sources.encode()).hexdigest()[:12]
        self.cluster = os.path.join(root, 'shop-' + made_from)
        self.sockets = os.path.join(root, 'run')
        self.postgres, self.memcached = free_port(), free_port()
        self.running = {}
        self.lock = None

    def __enter__(self):
        try:
            self.start()
        except BaseException:
            self.stop()
            raise
        return self

    def __exit__(self, *_):
        self.stop()

    def run(self, name, *args, **options):
        """One of PostgreSQL's programs, to its end; its output."""
        done = subprocess.run([os.path.join(self.programs, name), *args], capture_output=True,
                              text=True, env=self.environment(), check=False, **options)
        if done.returncode != 0:
            raise Missing('%s: %s' % (name, done.stderr.strip()[-2000:]))
        return done.stdout

    def environment(self):
        return {**os.environ, 'LD_LIBRARY_PATH': self.libraries, 'PGTZ': 'UTC', 'LC_ALL': 'C'}

    def sql(self, text, database=NAME):
        """Runs it as the one who may do all; the rows, a line for each, fields apart by '|'."""
        return self.run('psql', '-h', self.sockets, '-p', str(self.postgres), '-U', OWN, '-d',
                        database, '-v', 'ON_ERROR_STOP=1', '-XqAt', input=text)

    @contextlib.contextmanager
    def session(self):
        """What it runs is one session, by lines in and out, and rolled back at the end."""
        with subprocess.Popen(
                [os.path.join(self.programs, 'psql'), '-h', self.sockets, '-p',
                 str(self.postgres), '-U', OWN, '-d', NAME, '-XqAt'], text=True,
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=self.environment(),
                preexec_fn=ends_with_us(signal.SIGKILL)) as psql:
            yield psql

    def start(self):
        os.makedirs(self.sockets, mode=0o700, exist_ok=True)
        os.chmod(self.sockets, 0o700)
        self.lock = open(os.path.join(self.sockets, 'lock'), 'w', encoding='utf-8')
        end, told = time.monotonic() + PATIENCE, False
        while True:
            try:
                fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() > end:
                    raise Missing('the shop\'s databases run already, for another program, and did'
                                  ' so for %d s' % PATIENCE) from None
                if not told:
                    print('another program has the shop\'s databases: waiting for it, %d s at most'
                          % PATIENCE, file=sys.stderr, flush=True)
                    told = True
                time.sleep(0.5)
        if not os.path.exists(self.cluster):
            self.make()
        self.start_postgres()
        self.fresh()
        self.start_memcached()

    def make(self):
        """The cluster with the database `start`, which every run copies."""
        new = tempfile.mkdtemp(prefix='making-', dir=folder())
        whole, self.cluster = self.cluster, new
        try:
            self.run('initdb', '-D', new, '-L', self.share, '-U', OWN, '--auth-local=trust',
                     '--auth-host=scram-sha-256', '--no-locale', '-E', 'UTF8', '--set', 'jit=off')
            self.start_postgres()
            self.sql("create role %s login password '%s';\n" % (NAME, PASSWORD) +
                     'create database start owner %s;' % NAME, 'postgres')
            self.sql('set role %s;\n%s' % (NAME, self.sources), 'start')
            self.sql('vacuum (freeze, analyze);', 'start')
            self.stop_postgres()
        except BaseException:
            self.stop_postgres(signal.SIGQUIT)
            shutil.rmtree(new, ignore_errors=True)
            raise
        finally:
            self.cluster = whole
        os.rename(new, whole)

    def fresh(self):
        """The data as they were at the start. Connections to the old ones end."""
        self.sql('drop database if exists %s with (force);' % NAME, 'postgres')
        self.sql('create database %s template start owner %s strategy file_copy;' % (NAME, NAME),
                 'postgres')

    def spawn(self, name, args, sig):
        log = open(os.path.join(self.sockets, name + '.log'), 'wb')
        with log:
            self.running[name] = subprocess.Popen(
                args, stdin=subprocess.DEVNULL, stdout=log, stderr=log, env=self.environment(),
                preexec_fn=ends_with_us(sig), start_new_session=True)

    def wait_for(self, name, there):
        process = self.running[name]
        for _ in range(600):
            if process.poll() is not None:
                with open(os.path.join(self.sockets, name + '.log'), errors='replace',
                          encoding='utf-8') as log:
                    raise Missing('%s ended: %s' % (name, log.read()[-1000:]))
            if there():
                return
            time.sleep(0.05)
        raise Missing('%s did not start in 30 seconds' % name)

    def start_postgres(self):
        settings = {'listen_addresses': '127.0.0.1', 'port': self.postgres,
                    'unix_socket_directories': self.sockets, 'max_connections': 110,
                    'shared_buffers': '256MB', 'max_wal_size': '4GB', **self.more}
        self.spawn('postgres', [os.path.join(self.programs, 'postgres'), '-D', self.cluster,
                                *('-c%s=%s' % each for each in settings.items())], signal.SIGINT)

        def there():
            try:
                return self.run('pg_isready', '-h', '127.0.0.1', '-p', str(self.postgres))
            except Missing:
                return False
        self.wait_for('postgres', there)

    def start_memcached(self):
        self.spawn('memcached', [self.memcached_program, '-l', '127.0.0.1', '-p',
                                 str(self.memcached), '-U', '0', '-t', '2', '-m', '256', '-c',
                                 '1024'], signal.SIGTERM)

        def there():
            with contextlib.suppress(OSError):
                socket.create_connection(('127.0.0.1', self.memcached), 1).close()
                return True
            return False
        self.wait_for('memcached', there)

    def end(self, name, sig):
        process = self.running.pop(name, None)
        if process is None:
            return
        process.send_signal(sig)
        try:
            process.wait(30)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()

    def stop_postgres(self, sig=signal.SIGINT):
        self.end('postgres', sig)

    def stop_memcached(self):
        self.end('memcached', signal.SIGTERM)

    def stop(self):
        self.stop_memcached()
        self.stop_postgres()
        if self.lock is not None:
            self.lock.close()
            self.lock = None

    def for_a_server(self, postgres=None, memcached=None):
        """How each server of the shop is told where they are (contract.md, "How a server
        starts"). The arguments are other ports, of relays in front of them."""
        return ['--postgres', '127.0.0.1:%d' % (postgres or self.postgres),
                '--memcached', '127.0.0.1:%d' % (memcached or self.memcached)]


def main():
    if len(sys.argv) != 1:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    try:
        with Databases() as both:
            print('A server of the shop finds them with', ' '.join(both.for_a_server()))
            print('PostgreSQL: user, password and database are "%s".' % NAME)
            print('Enter ends both.', flush=True)
            sys.stdin.readline()
    except Missing as why:
        print('database:', why, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
