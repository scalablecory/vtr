"""The suite's databases in the machine that they have to themselves.

The same class as for those in WSL, with the same settings and data: database.py itself runs in the
machine (serve.py). Here are its rows, by psql over a socket that leads there, and what starts and
stops it. A server is told the machine's address and calls it by itself.
"""
import contextlib
import json
import os
import signal
import socket
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.dirname(HERE)
sys.path[:0] = [SUITE]
import control  # noqa: E402
import database  # noqa: E402

FILES = ('database.py', 'installed.py', 'contract.md', 'techempower.md', 'data.sql',
         'techempower.sql', 'machine/serve.py')
PATIENCE = 300  # seconds for one call: the first start makes the data


class Databases(database.Databases):
    """`way` is a control.Control, `address` the machine's, `name` tells this set from another."""

    def __init__(self, way, address, more=None, cold=database.COLD, name='shop'):
        super().__init__(more, cold)
        self.way, self.host, self.name = way, address, name
        self.there = '/srv/' + name
        self.forwards = []

    def start(self):
        """Where another program has this folder's databases, it waits as for those in WSL."""
        self.take_lock()
        self.serve()
        self.forward('127.0.0.1:%d' % self.memcached, '127.0.0.1:%d' % self.memcached)
        name = '.s.PGSQL.%d' % self.postgres
        self.forward(os.path.join(self.sockets, name), '%s/run/%s' % (self.there, name))
        self.call('start', more=self.more, cold=self.cold)
        self.tell_load()

    def serve(self):
        """The service there, with this checkout's own files."""
        self.way.send(self.there + '/suite', [os.path.join(SUITE, each) for each in FILES])
        self.way.run('chown', 'bench:bench', self.there)
        unit = 'databases-' + self.name
        self.way.run('systemctl', 'stop', unit, check=False)  # one that an earlier run left
        self.way.run('sh', '-c', 'rm -f "$0"/calls; systemctl reset-failed "$1" 2>/dev/null; true',
                     self.there, unit)
        self.way.run(
            'systemd-run', '--quiet', '--unit', unit, '--uid', 'bench', '--gid', 'bench',
            '--setenv', 'VTR_BENCH=' + self.there, '--property', 'KillMode=mixed',
            '--property', 'LimitNOFILE=65536', '/usr/bin/python3', self.there + '/suite/serve.py',
            self.there + '/calls', self.host, str(self.postgres), str(self.memcached))
        self.calls = self.way.path('calls-' + self.name)
        self.forward(self.calls, self.there + '/calls')

    def forward(self, here, there):
        self.way.forward(here, there)
        self.forwards.append((here, there))

    def call(self, what, /, **arguments):
        """One of serve.CALLS, to its end."""
        end = time.monotonic() + 20
        while True:
            self.way.connect()
            said = ''
            # ssh takes a connection also while nobody listens there yet, and then ends it.
            with socket.socket(socket.AF_UNIX) as line, \
                    contextlib.suppress(ConnectionError, FileNotFoundError):
                line.settimeout(PATIENCE)
                line.connect(self.calls)
                with line.makefile('rw', encoding='utf-8') as file:
                    file.write(json.dumps({'call': what, **arguments}) + '\n')
                    file.flush()
                    said = file.readline()
            if said:
                break
            if time.monotonic() > end:
                raise control.Lost('the databases\' machine does not answer: ' + self.way.run(
                    'journalctl', '-u', 'databases-' + self.name, '-n', '5', '-o', 'cat'))
            time.sleep(0.1)
        said = json.loads(said)
        if 'why' in said:
            raise database.Missing('in the databases\' machine: ' + said['why'])
        return said['gave']

    def start_postgres(self):
        self.call('start_postgres')

    def stop_postgres(self, sig=signal.SIGINT):
        self.call('stop_postgres', sig=int(sig))

    def start_memcached(self):
        self.call('start_memcached')

    def stop_memcached(self):
        self.call('stop_memcached')

    def send_signal(self, name, sig):
        self.call('send_signal', name=name, sig=int(sig))

    def stop(self):
        if self.holds_lock:
            self.way.run('systemctl', 'stop', 'databases-' + self.name, check=False)
        while self.forwards:
            self.way.end_forward(*self.forwards.pop())
        self.let_go()
