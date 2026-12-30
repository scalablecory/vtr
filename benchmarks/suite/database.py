#!/usr/bin/env python3
"""PostgreSQL and memcached for the shop (contract.md), with its data, on 127.0.0.1 alone, and on
WSL's own address too for a suite whose servers run on Windows or are a machine.

  database.py                      # starts both, says how a server reaches them, ends with Enter
  database.py --sessions 4000000   # with so many cold sessions, for a long run (contract.md)
  database.py --techempower        # PostgreSQL as TechEmpower has it, for its tests alone
  database.py --counts             # what the ones that run now hold, for the load tool

Both are the system's, or those in the suite's folder (installed.py). The services that the system's
packages bring are not used and not touched. The folder is ~/.local/opt/vtr-bench, or the one that
VTR_BENCH names. The data are made once and kept there, in a folder named after what they were made
from. Each start has a fresh copy.

Both end with this process, however it ends: the kernel tells them. They run on the processors that
this process may use.
"""
import argparse
import collections
import contextlib
import ctypes
import fcntl
import hashlib
import json
import os
import random
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

import consumed
import installed

HERE = os.path.dirname(os.path.abspath(__file__))
OWN = 'bench'  # who made the cluster, let in over the socket of this user's own folder alone
NAME = PASSWORD = 'shop'  # of the servers' user, over TCP. As public as the data
LOCAL = '127.0.0.1'
# Who gets into PostgreSQL when it listens beyond LOCAL: from elsewhere the servers' user alone, to
# its database alone, with its password. A machine on Hyper-V has an address of its own each time.
LET_IN = """local all all trust
host all all 127.0.0.1/32 scram-sha-256
host %s %s all scram-sha-256
""" % (NAME, NAME)
PR_SET_PDEATHSIG = 1
PATIENCE = 120  # seconds, for another program that has the databases
WAITS = 'waiting for another program'  # begins the line that says so
NOTE = 'VTR_DATABASES'  # in the environment: the file about their machine (machine/place.py)
COLD = 200_000  # sessions that no cache has, as data.sql makes them
MOST_COLD = 100_000_000  # 15 GB
# The next of these sessions, and the last. The load tool maps the file and counts the first number
# up as it uses them (load/cold.hpp), so it is right however a run ends, and for two at once.
COLD_FILE = '=II'
# Of the orders and the stock that data.sql makes.
FIRST_ORDERS, FIRST_STOCK = 200_000, 9_999 * 1_000_000_000
# What the load tool compares with the answers that it got (load/kept_work.hpp), all of one moment:
# `sold` is in the lines of the new orders, and `taken` is missing from the stock. bad_totals are
# the new orders whose total is not that of their lines, bad_prices the lines whose price is not the
# product's, and `customers` is the sum of their customers' ids. The bytes are those of all tables
# with their indexes, and of the log that was ever written.
COUNTS = """with placed as (select * from orders where id > %(orders)d),
  lines as (select * from order_lines where order_id > %(orders)d)
select row_to_json(q) from (select
  (select count(*) from orders) as orders,
  (select count(*) from order_lines) as lines,
  (select count(*) from sessions) as sessions,
  (select coalesce(sum(quantity), 0) from lines) as sold,
  (select %(stock)d - sum(stock) from products) as taken,
  (select count(*) from placed left join (
     select order_id, sum(quantity * price_cents::bigint) as total from lines group by order_id
   ) l on l.order_id = placed.id where placed.total_cents is distinct from l.total) as bad_totals,
  (select count(*) from lines join products p on p.id = lines.product_id
    where lines.price_cents <> p.price_cents) as bad_prices,
  (select coalesce(sum(customer_id), 0) from placed) as customers,
  (select count(*) from placed) as new_orders,
  pg_database_size(current_database()) as bytes,
  (pg_current_wal_insert_lsn() - '0/0')::bigint as log_bytes,
  current_setting('server_version') as postgres,
  to_char(pg_postmaster_start_time() at time zone 'utc',
          'YYYY-MM-DD"T"HH24:MI:SS.US"Z"') as began) q;""" % {
      'orders': FIRST_ORDERS, 'stock': FIRST_STOCK}


# For TechEmpower's tests: PostgreSQL's settings in toolset/databases/postgres/postgresql.conf of
# its repository, revision 57d92fbec6f8fd7431bc77326dd0484e60c96e20. techempower.md, "Its
# PostgreSQL", names those that are left out. Its max_wal_size is PostgreSQL's own.
TECHEMPOWER = {
    'max_connections': 2000, 'ssl': 'off', 'shared_buffers': '256MB', 'work_mem': '64MB',
    'maintenance_work_mem': '512MB', 'wal_level': 'minimal', 'max_wal_senders': 0,
    'synchronous_commit': 'off', 'checkpoint_completion_target': 0.9, 'max_wal_size': '1GB',
    'random_page_cost': 2, 'effective_cache_size': '8GB', 'log_line_prefix': '%t ',
    'track_activity_query_size': 2048, 'shared_preload_libraries': 'pg_stat_statements',
    'pg_stat_statements.track': 'all', 'pg_stat_statements.max': 500_000,
    'max_pred_locks_per_transaction': 256}


class Missing(Exception):
    """A program is not there, or does not start; the text is for a person."""


def folder():
    return os.environ.get('VTR_BENCH') or os.path.expanduser('~/.local/opt/vtr-bench')


def run_folder():
    """What one run has here: sockets, ports, logs. That of databases in a machine goes with it, and
    so nobody waits there for a program that has those in WSL."""
    if note := os.environ.get(NOTE):
        return os.path.join(os.path.dirname(note), 'run-' + os.path.basename(folder()))
    return os.path.join(folder(), 'run')


def lock(name, what):
    """The open file, whose lock is this program's until it is closed. Says that it waits, and
    raises Missing after PATIENCE seconds."""
    file = open(name, 'w', encoding='utf-8')
    end, told = time.monotonic() + PATIENCE, False
    while True:
        try:
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return file
        except OSError:
            if time.monotonic() > end:
                file.close()
                raise Missing('another program has %s, and had for %d s' % (what, PATIENCE)
                              ) from None
            if not told:
                print('%s: it has %s; %d s at most' % (WAITS, what, PATIENCE), file=sys.stderr,
                      flush=True)
                told = True
            time.sleep(0.5)


given = collections.deque(maxlen=1000)  # by free_port(), the last ones: a long run has many starts


def free_port():
    """One for TCP and UDP, which its program takes a few seconds later. Until then no connection of
    another program gets it: the system gives them ports from 32768 up (ip_local_port_range). Nor
    does this program give it to somebody else."""
    while True:
        port = random.randrange(20000, 32768)
        if port in given:
            continue
        given.append(port)
        with (contextlib.suppress(OSError), socket.socket() as one,
              socket.socket(type=socket.SOCK_DGRAM) as other):
            one.bind(('127.0.0.1', port))
            other.bind(('127.0.0.1', port))
            return port


def own_address():
    """WSL's address on the network that it shares with Windows alone, which a new start of WSL
    changes. In its other ways of working that network is the computer's own: then nothing here is
    to listen there."""
    def said(*command):
        with contextlib.suppress(OSError):
            return subprocess.run(command, capture_output=True, text=True, check=False).stdout
        return ''
    way = said('wslinfo', '--networking-mode').strip()
    if way != 'nat':
        raise Missing('the databases are opened to Windows only where WSL has a network of its own'
                      ' (networkingMode "nat"), and here it says "%s"' % way)
    found = re.search(r'^\s+inet ([0-9.]+)/', said('ip', '-4', 'address', 'show', 'eth0'), re.M)
    if not found:
        raise Missing('WSL has no address at eth0, by which Windows reaches the databases')
    return found.group(1)


def refuse_taken(host, ports):
    """Raises Missing, with who has it, when one of them is taken."""
    for port in ports:
        for address in (LOCAL, host):
            with socket.socket() as probe:
                probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                try:
                    probe.bind((address, port))
                except OSError:
                    said = subprocess.run(['ss', '-Hltnp', 'sport = :%d' % port], text=True,
                                          capture_output=True, check=False).stdout
                    who = sorted(set(re.findall(r'\("([^"]*)",pid=(\d+)', said)))
                    raise Missing('port %d, which the machine is to find a database at, is taken by'
                                  ' %s' % (port, ' and '.join('%s (process %s)' % each for each in
                                                              who) or 'a program of another user'
                                           )) from None


def schema():
    """The contract's own text in each of its two parts, so that there is one, and their data."""
    whole = ''
    for part, data in (('contract.md', 'data.sql'), ('techempower.md', 'techempower.sql')):
        with open(os.path.join(HERE, part), encoding='utf-8') as f:
            whole += re.search(r'^## Schema\n+```sql\n(.*?)^```', f.read(), re.M | re.S).group(1)
        with open(os.path.join(HERE, data), encoding='utf-8') as f:
            whole += f.read()
    return whole


def contract_version():
    with open(os.path.join(HERE, 'contract.md'), encoding='utf-8') as f:
        return re.search(r'^Version (\d+),', f.read(), re.M).group(1)


def ends_with_us(sig):
    """For a child, before it becomes its program: it gets `sig` when the parent has gone."""
    parent, libc = os.getpid(), ctypes.CDLL(None)  # not in the child of a program with threads

    def before():
        libc.prctl(PR_SET_PDEATHSIG, sig)
        if os.getppid() != parent:
            os._exit(1)
    return before


class Databases:
    """Both programs, running from start() to stop(). postgres and memcached are ports. `more` are
    settings of PostgreSQL beside the suite's own; `cold` is how many sessions there are that no
    cache has, COLD or more."""

    def __init__(self, more=None, cold=COLD):
        root = folder()
        self.more = more or {}
        self.cold = cold
        self.its = installed.Installed(root)
        for name, program in (('PostgreSQL 16 or newer', self.its.postgres),
                              ('memcached', self.its.memcached)):
            if program is None:
                raise Missing('%s is not there' % name)
        self.programs = os.path.dirname(self.its.postgres)
        self.sources = schema()
        self.made_from = hashlib.sha256(self.sources.encode()).hexdigest()[:12]
        # Another PostgreSQL does not read what 16 made.
        self.cluster = os.path.join(root, 'shop-' + self.made_from + (
            '' if self.its.version == 16 else '-%d' % self.its.version))
        self.sockets = run_folder()
        self.postgres, self.memcached = free_port(), free_port()
        self.host, self.fixed = LOCAL, False  # where a server finds them; ports that others chose
        self.running = {}
        self.lock, self.holds_lock = None, False
        # The ports, for --counts; and which cold session is the next (COLD_FILE).
        self.ports_file = os.path.join(self.sockets, 'ports')
        self.cold_file = os.path.join(self.sockets, 'cold')

    def open_to_windows(self, ports=None):
        """Before start(): they listen on WSL's own address too, where programs of Windows and its
        machines call them. `ports` are PostgreSQL's and memcached's; start() raises Missing when
        one of them is taken, and never takes another."""
        self.host = own_address()
        if ports:
            (self.postgres, self.memcached), self.fixed = ports, True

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
        return {**os.environ, **self.its.environment(), 'PGTZ': 'UTC', 'LC_ALL': 'C'}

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

    def take_lock(self):
        """One program at a time has the databases of a folder."""
        os.makedirs(self.sockets, mode=0o700, exist_ok=True)
        os.chmod(self.sockets, 0o700)
        self.lock = lock(os.path.join(self.sockets, 'lock'),
                         'the shop\'s databases of ' + folder())
        self.holds_lock = True

    def start(self):
        self.take_lock()
        if self.fixed:
            refuse_taken(self.host, (self.postgres, self.memcached))
        if not os.path.exists(self.cluster):
            self.make()
        self.start_postgres()
        self.fresh()
        self.start_memcached()
        self.tell_load()

    def tell_load(self):
        """What the load tool and --counts find beside the databases."""
        self.write(self.cold_file, struct.pack(COLD_FILE, 1, self.cold))
        self.write(self.ports_file, json.dumps([self.postgres, self.memcached]).encode())

    def make(self):
        """The cluster with the database `start`, which every run copies."""
        new = tempfile.mkdtemp(prefix='making-', dir=folder())
        whole, self.cluster = self.cluster, new
        try:
            self.run('initdb', '-D', new, '-L', self.its.share, '-U', OWN, '--auth-local=trust',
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
        if self.cold > COLD:
            self.add_cold()

    def add_cold(self):
        """Sessions COLD + 1 up to self.cold, by data.sql's own statement with other numbers."""
        (statement,) = re.findall(r'^insert into sessions .*?;', self.sources, re.M | re.S)
        for old, new in (('generate_series(1, 10000)', 'generate_series(1, 0)'),
                         ('generate_series(1, %d)' % COLD,
                          'generate_series(%d, %d)' % (COLD + 1, self.cold))):
            if statement.count(old) != 1:
                raise Missing('data.sql has not one "%s" for the sessions' % old)
            statement = statement.replace(old, new)
        # The rest is so that no run begins with the work that these leave behind.
        self.sql(statement + '\nvacuum (freeze, analyze) sessions;\ncheckpoint;')

    @staticmethod
    def write(name, content):
        """In one step: who has the old one open keeps that."""
        with open(name + '.new', 'wb') as f:
            f.write(content)
        os.replace(name + '.new', name)

    def takes(self):
        """The bytes on the disk of each of consumed.PLACES."""
        log = os.path.join(self.cluster, 'pg_wal')
        return [consumed.size_of(self.cluster, but=(log,)), consumed.size_of(log),
                consumed.size_of(self.sockets)]

    @classmethod
    def that_run(cls):
        """Those that another program has started."""
        its = cls()
        try:
            with open(its.ports_file, encoding='utf-8') as f:
                its.postgres, its.memcached = json.load(f)
        except (OSError, ValueError):
            raise Missing('the shop\'s databases do not run: benchmarks/suite/database.py starts'
                          ' them') from None
        return its

    def counts(self):
        """What they hold now, where COLD_FILE is, and at which ports they listen."""
        counts = json.loads(self.sql(COUNTS))
        with (socket.create_connection(('127.0.0.1', self.memcached), 5) as line,
              line.makefile('rb') as reply):
            line.sendall(b'stats\r\n')
            for words in iter(lambda: reply.readline().split(), [b'END']):
                if not words:
                    raise Missing('memcached told no numbers')
                # Its misses are no such number: a client that asks for a key and for the right to
                # fill it at once (mg with N) has none.
                if name := {b'cmd_get': 'asked', b'cmd_set': 'stored'}.get(words[1]):
                    counts[name] = int(words[2])
                elif words[1] == b'version':
                    counts['memcached'] = words[2].decode('ascii', 'replace')
        return {**counts, 'cold_file': self.cold_file, 'contract': contract_version(),
                'data': self.made_from, 'ports': [self.postgres, self.memcached]}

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

    def log_at_most(self, wanted):
        """Of `wanted` ("4GB", "256MB") what the disk has room for. PostgreSQL's log passes its
        limit while a checkpoint runs, and the orders need room too: so a third of the disk,
        whatever is used of it now, that a second start gets the same as the first."""
        room = shutil.disk_usage(folder()).total // 3 >> 20
        megabytes = int(wanted[:-2]) * {'MB': 1, 'GB': 1024}[wanted[-2:]]
        return wanted if megabytes <= room else '%dMB' % room

    def start_postgres(self):
        settings = {'listen_addresses': self.addresses(), 'port': self.postgres,
                    'unix_socket_directories': self.sockets, 'max_connections': 110,
                    'shared_buffers': '256MB', 'max_wal_size': '4GB', **self.more}
        settings['max_wal_size'] = self.log_at_most(settings['max_wal_size'])
        if self.host != LOCAL:  # else the cluster's own, which lets nobody else in
            settings['hba_file'] = os.path.join(self.sockets, 'let_in')
            self.write(settings['hba_file'], LET_IN.encode())
        self.spawn('postgres', [os.path.join(self.programs, 'postgres'), '-D', self.cluster,
                                *('-c%s=%s' % each for each in settings.items())], signal.SIGINT)

        def there():
            try:
                return self.run('pg_isready', '-h', '127.0.0.1', '-p', str(self.postgres))
            except Missing:
                return False
        self.wait_for('postgres', there)

    def addresses(self):
        """All that they listen on."""
        return LOCAL if self.host == LOCAL else '%s,%s' % (LOCAL, self.host)

    def start_memcached(self):
        self.spawn('memcached', [self.its.memcached, '-l', self.addresses(), '-p',
                                 str(self.memcached), '-U', '0', '-t', '2', '-m', '256', '-c',
                                 '1024'], signal.SIGTERM)
        self.wait_for('memcached', lambda: self.listens(self.memcached))

    @staticmethod
    def listens(port):
        with contextlib.suppress(OSError):
            socket.create_connection(('127.0.0.1', port), 1).close()
            return True
        return False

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

    def send_signal(self, name, sig):
        """To "postgres" or "memcached" while it runs."""
        self.running[name].send_signal(sig)

    def log_size(self):
        """How many bytes PostgreSQL's log has, for log_from()."""
        return os.path.getsize(os.path.join(self.sockets, 'postgres.log'))

    def log_from(self, begin):
        """What it has from that byte on."""
        with open(os.path.join(self.sockets, 'postgres.log'), encoding='utf-8') as f:
            f.seek(begin)
            return f.read()

    def logs(self):
        """The files of this computer with all that both said, if there are any."""
        return [os.path.join(self.sockets, name + '.log') for name in ('postgres', 'memcached')]

    def stop(self):
        self.stop_memcached()
        self.stop_postgres()
        self.let_go()

    def let_go(self):
        if self.lock is not None:
            # Without the lock they are another program's.
            for name in (self.ports_file, self.cold_file) if self.holds_lock else ():
                with contextlib.suppress(OSError):
                    os.unlink(name)
            self.holds_lock = False
            self.lock.close()
            self.lock = None

    def for_a_server(self, postgres=None, memcached=None):
        """How each server of the shop is told where they are (contract.md, "How a server
        starts"). The arguments are other ports, of conformance.py's relays in front of them."""
        return ['--postgres', '%s:%d' % (self.host, postgres or self.postgres),
                '--memcached', '%s:%d' % (self.host, memcached or self.memcached)]


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--sessions', type=int, default=COLD, metavar='N',
                        help='sessions that no cache has, each for one request: %d usually. A '
                             'million takes half a minute and 150 MB' % COLD)
    parser.add_argument('--techempower', action='store_true',
                        help='PostgreSQL with the settings that its tests have (techempower.md)')
    parser.add_argument('--counts', action='store_true')
    asked = parser.parse_args()
    if not COLD <= asked.sessions <= MOST_COLD:
        parser.error('--sessions takes %d to %d, not %d' % (COLD, MOST_COLD, asked.sessions))
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    try:
        if asked.counts:
            print(json.dumps(Databases.that_run().counts()))
            return 0
        with Databases(TECHEMPOWER if asked.techempower else None, asked.sessions) as both:
            print('A server of the shop finds them with', ' '.join(both.for_a_server()))
            print('PostgreSQL: user, password and database are "%s".' % NAME)
            print('Enter ends both.', flush=True)
            sys.stdin.readline()
    except (Missing, OSError) as why:
        # The load tool reads what --counts prints, also why there is nothing.
        print('database:', why, file=sys.stdout if asked.counts else sys.stderr)
        return 1
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
