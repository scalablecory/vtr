"""A server as the suite measures it, before databases of its own, and who gets which processors."""
import collections
import contextlib
import os

import conformance
import database
import on_hyperv
import on_windows
import place
from suite_notes import Cannot


def core_of(processor):
    name = '/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list' % processor
    try:
        with open(name, encoding='ascii') as f:
            return f.read().strip()
    except OSError:
        return str(processor)


def one_of_each_core(allowed, core=core_of):
    first = {}
    for processor in sorted(allowed):
        first.setdefault(core(processor), processor)
    return list(first.values())


class Division:
    """Which processors the server, the load tool and the databases have, on cores of their own."""

    def __init__(self, text, there):
        """`text` is as 2/2/4, or None for a quarter, a quarter and half of what is there."""
        if text is None:
            if len(there) < 4:
                raise Cannot('this shell may use %d cores, and it takes 4: one for the server, one '
                             'for the load tool and two for the databases' % len(there))
            quarter = len(there) // 4
            text = '%d/%d/%d' % (quarter, quarter, len(there) - 2 * quarter)
        parts = text.split('/')
        if len(parts) != 3 or not all(part.isdecimal() and int(part) > 0 for part in parts):
            raise Cannot('--division takes three numbers of processors, as 2/2/4: of the server, '
                         'the load tool and the databases')
        server, tool, stores = map(int, parts)
        if server + tool + stores > len(there):
            raise Cannot('--division %s takes %d cores, and this shell may use %d' % (
                text, server + tool + stores, len(there)))
        self.server = there[:server]
        self.tool = there[server:server + tool]
        self.databases = there[len(there) - stores:]

    def text(self):
        many = len(self.server)
        return ('Processors: the server on %s, the load tool on %s, %s %s. A server '
                'on %d of them says nothing of one on more.' % (
                    *(','.join(map(str, each)) for each in (self.server, self.tool)),
                    'left for the machine of the databases:' if place.of() else 'the databases on',
                    ','.join(map(str, self.databases)), many))


class Apart(database.Databases):
    """The databases in WSL, on processors of their own."""

    def __init__(self, given, cold, more):
        super().__init__(more, cold)
        self.given = given

    def start(self):
        before = os.sched_getaffinity(0)
        os.sched_setaffinity(0, self.given)
        try:
            super().start()
        finally:
            os.sched_setaffinity(0, before)


class Measured(conformance.Shop):
    """A server as it is measured: it calls the databases themselves, which log nothing. The base
    has relays between them, for its cases, so its constructor is not for this. `more` are settings
    of PostgreSQL beside the suite's own."""

    def __init__(self, command, way, division, cold, more):  # noqa: super().__init__ is left out
        self.on_windows, self.processors_there = command[0].endswith('.exe'), division.server
        self.data = (place.here(more, cold) if place.of(self.on_windows) else
                     Apart(division.databases, cold, more))
        self.command, self.way, self.server = command, way, None
        self.port, self.safe_port, self.clear_port = (database.free_port() for _ in range(3))
        self.certificate = os.path.join(self.data.sockets, 'server.pem')
        self.home = os.path.join(self.data.sockets, 'home')

    def start(self):
        self.look_at_databases()
        super().start()
        self.look_at_settings()

    def words(self):
        """The last lines of the server and of memcached, and those of PostgreSQL that tell a
        failure. They are gone when it stops."""
        out = []
        for file in (os.path.join(self.data.sockets, 'server.log'), *self.data.logs()):
            signs = ('ERROR:', 'FATAL:', 'PANIC:') if file.endswith('postgres.log') else ('',)
            with contextlib.suppress(FileNotFoundError), \
                    open(file, encoding='utf-8', errors='replace') as f:
                out += collections.deque(
                    (line for line in f if any(sign in line for sign in signs)), 200)
        return ''.join(out)

    def look_at_settings(self):
        """Asks PostgreSQL itself. Raises database.Missing when it runs as for conformance.py, which
        has it log each statement."""
        its = self.data.sql('select name from (values %s) its (name, value)'
                            ' where current_setting(name) = value' % ', '.join(
                                "('%s', '%s')" % each for each in conformance.OF_THE_CASES.items()))
        if its:
            raise database.Missing('PostgreSQL has settings of the contract\'s cases, and is not to'
                                   ' be measured with them: ' + ', '.join(its.split()))

    @staticmethod
    def look_at_databases():
        """Before each start: what conformance.py does to their machine's network is no part of a
        measurement. Raises database.Missing."""
        if its := place.of():
            its.refuse_faults()

    def address(self, way):
        """What the load tool is told to ask it this way."""
        if self.on_windows:
            return on_windows.address(self, way)
        safe = ['https://127.0.0.1:%d' % self.safe_port, '--trust', self.certificate]
        return {'http1': ['http://127.0.0.1:%d' % self.port], 'https': safe,
                'h2c': ['http://127.0.0.1:%d' % self.clear_port, '--http2'],
                'h2': [*safe, '--http2'], 'h3': [*safe, '--http3']}[way]


class AsMachine(Measured):
    """vtr's shop as a machine of its own, asked from Windows. `machine` is its start."""

    def __init__(self, machine, division, cold, more):
        place.of(machine.elsewhere)  # or it says what is missing
        super().__init__(['no command'], 'http1', division, cold, more)
        self.machine = machine

    def start(self):
        self.look_at_databases()
        self.data.start()
        self.look_at_settings()
        key = self.key_file()
        self.certify(key)
        with open(os.path.join(self.data.sockets, 'server.log'), 'wb') as log:
            self.server = on_hyperv.Machine(
                self.machine, {'--certificate': self.certificate, '--key': key},
                [*self.data.for_a_server(), *self.settings], len(self.processors_there), log)

    def address(self, way):
        return [*on_windows.words_to_ask(
            *(self.server.address(name) for name in ('--listen', '--listen-h2c', '--listen-tls')),
            self.certificate, way), '--elsewhere',  # its address is not the computer's
                *(['--h3-to-machine'] if way == 'h3' else [])]

    def stop(self):
        if self.server:
            self.server.kill()
            self.server.wait()
            self.server = None
        super().stop()
