#!/usr/bin/env python3
"""Measures the suite's servers beside each other, and makes a page of it: the baseline.

  suite.py FOLDER                   # all servers, ten starts of each in turns
  suite.py FOLDER --starts 1        # tries it, without a verdict
  suite.py FOLDER --division 1/2/4 --ways http1,https
                                    # processors of the server, the load tool and the databases;
                                    # these two ways take about two hours, all five about four
  suite.py FOLDER --rows me,db,at-once
                                    # other requests than `browse`, each in FOLDER/ROW with a page
                                    # of its own; --help says which there are
  suite.py FOLDER --windows         # servers and load tool as programs of Windows (on_windows.py)
  suite.py FOLDER --windows --databases vtr-databases
                                    # and the databases in a machine of their own on Hyper-V
  suite.py FOLDER --try --rows all  # the whole path for each row, with loads of a second: whether
                                    # it works, on a busy computer too

The same command goes on in a folder that was begun: what is there is not measured again, and when
all is there it only makes the page (FOLDER/page.txt, and on the screen). Ctrl+C ends it with all
that it started. The folder keeps a result of the load tool for each start and row, so that
compare.py can look at any two servers.

Before the first start each server has to do what contract.md says (conformance.py), and the rates
at which it uses 25, 50 and 75 % of its processors are looked for once, by each way. Each start has
a fresh database and a fresh server, and the servers take turns: A B C, C B A. A turn in which a
server failed is repeated once at the end.

A start begins with full load by all ways at once, until the server no longer gets faster by it
(warming.py). That takes 40 s, for .NET some two minutes, and the page says how long it was.

Keep the computer quiet meanwhile. Programs that compute beside it are waited for, for two minutes
at most, and named on the page; one start alone waits for nobody. Windows' own programs are not seen
from WSL.

It ends with 0 when all rows have a number, with 1 when one has none, and with 2 when it could not
begin.
"""
import argparse
import collections
import concurrent.futures
import contextlib
import dataclasses
import hashlib
import json
import math
import os
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, 'tools/perf'))
import built  # noqa: E402
import conformance  # noqa: E402
import database  # noqa: E402
import lock  # noqa: E402
import on_hyperv  # noqa: E402
import on_windows  # noqa: E402
import place  # noqa: E402
import processors  # noqa: E402
import programs as programs_of  # noqa: E402
import readable  # noqa: E402
import suite_page  # noqa: E402
import suite_rows  # noqa: E402
import warming  # noqa: E402

TREE = 'build/' + programs_of.SHIPPED  # of vtr's shop too: one tree for both
LOAD = TREE + '/vtr/load/load'
FORMAT = 'vtr suite 2'  # 1 had the shares of the processors by one way alone
SHORT_WARM_UP = 3  # seconds before each row, for its connections; the load tool adds what it takes
FULL_SECONDS, RATE_SECONDS = 12, 7
SESSION = 30e-6  # seconds to write one into the fresh database
CONNECTIONS = 64
PLAIN = {'arguments': ['--connections', '20'], 'environment': {}}  # as conformance.Shop starts one
QUIET = 0.25  # processors' worth of other programs that may compute
PATIENCE = 120  # seconds to wait for that
ROOM = 5_000_000_000  # bytes on the disk
MEMORY = 3_000_000_000
MACHINE_OF_DATABASES = 'the machine of the databases'  # in suite.json when they have one


class Cannot(Exception):
    """The text is for a person."""


class Server:
    """`speaks` has the ways of asking.WAYS, `lacks` the scenarios whose call it has not got yet,
    and `ours` that vtr's own build makes it. `most` has the processors that a way takes, {way:
    processors}: on more the server starts without it. `machine` makes the start of a server that
    is a machine of its own (on_hyperv.py), and `waits` has why it is not asked a way that it does
    speak. The programs are in programs.py."""

    def __init__(self, speaks, lacks=(), ours=False, most=(), machine=None, waits=()):
        self.speaks, self.lacks, self.ours, self.most = speaks, lacks, ours, dict(most)
        self.machine, self.waits = machine, dict(waits)

    def speaks_on(self, processors):
        return tuple(way for way in self.speaks
                     if way not in self.most or processors <= self.most[way])


SERVERS = {
    'vtr': Server(tuple(suite_page.WAYS), ours=True),
    'tokio': Server(tuple(suite_page.WAYS)),
    'aspnet': Server(tuple(suite_page.WAYS)),
}
MACHINES = ('hyperv', 'machine')  # those that take_machine() adds


def not_there(name, row, way, processors):
    """Why the server, on so many processors, cannot be asked for a row this way; empty: it can."""
    its, title, spoken = SERVERS[name], suite_page.TITLES[name], suite_page.WAYS[way]
    if way in its.waits:
        return its.waits[way]
    if way not in its.speaks:
        return "%s's shop does not speak %s yet" % (title, spoken)
    if way not in its.speaks_on(processors):
        return "%s's shop speaks %s on %d processor%s at most so far, and has %d here" % (
            title, spoken, its.most[way], 's' * (its.most[way] > 1), processors)
    if row.scenario in its.lacks:
        return "%s's shop has no /%s yet" % (title, row.scenario)
    return ''


def take_windows():
    """From here on the load tool and the servers are the programs of Windows."""
    global LOAD  # noqa: PLW0603 - one run of this program has one system
    LOAD = on_windows.LOAD


def take_machine(command=None):
    """vtr's shop as a machine of its own is a server too, by its name, which this returns: on
    Hyper-V, or `command` in WSL starts it, for a trial of all but Hyper-V."""
    name = MACHINES[1 if command else 0]
    SERVERS[name] = Server(
        SERVERS['vtr'].speaks, ours=True,
        waits={'h3': 'Windows reaches a machine in WSL by TCP alone'} if command else {},
        machine=lambda: on_hyperv.Here(command) if command else on_hyperv.HyperV(on_hyperv.IMAGE))
    return name


def program_of(name, scenario, windows):
    """What serves a scenario (programs.py). A machine has one image for all."""
    if not SERVERS[name].machine:
        return programs_of.of_row(name, scenario, windows=windows)
    return dataclasses.replace(programs_of.of_row('vtr', scenario), name=name,
                               program=on_hyperv.IMAGE)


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
        self.data = place.here(more, cold) if place.of() else Apart(division.databases, cold, more)
        self.command, self.way, self.server = command, way, None
        self.on_windows, self.processors_there = command[0].endswith('.exe'), division.server
        if self.on_windows:
            self.data.open_to_windows()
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
        super().__init__(['no command'], 'http1', division, cold, more)
        self.machine = machine
        machine.open(self.data)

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


def digest(name):
    with open(name, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def keep_json(name, value):
    """In one step, so that a file that is there is whole."""
    with open(name + '.new', 'w', encoding='utf-8') as f:
        json.dump(value, f, indent=1)
    os.replace(name + '.new', name)


def read_json(name):
    """None: it is not there."""
    try:
        with open(name, encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        return None
    except ValueError as why:
        raise Cannot('%s is damaged: %s' % (name, why)) from None


def remove(*names):
    for name in names:
        with contextlib.suppress(FileNotFoundError):
            os.remove(name)


def last_line(name):
    with open(name, encoding='utf-8', errors='replace') as f:
        return (f.read().strip().splitlines() or ['it said nothing'])[-1]


def not_built(program):
    """Why a program of vtr's own build is not of the sources that are there; empty: it is."""
    tree = '/'.join(program.split('/')[:2])  # build/PRESET
    how = 'tools/check.py build -p %s %s' % (
        os.path.basename(tree), os.path.splitext(os.path.basename(program))[0])
    if not os.path.exists(os.path.join(ROOT, program)):
        return '%s is not there: %s' % (program, how)
    # Linking an image's .elf makes its .img too, and ninja does not know that name.
    known, end = os.path.splitext(os.path.relpath(program, tree))
    said = subprocess.run(['ninja', '-C', os.path.join(ROOT, tree), '-n',
                           known + {'.img': '.elf'}.get(end, end)],
                          capture_output=True, text=True, check=False)
    return '' if 'no work to do' in said.stdout else (
        '%s is not of the sources that are there now: %s' % (program, how))


def ticks():
    """What all processors computed so far, in ticks: all but idle and waiting for a disk."""
    with open('/proc/stat', encoding='ascii') as f:
        words = f.readline().split()
    return sum(map(int, words[1:4])) + sum(map(int, words[6:9]))


def of_programs():
    """Of each program its name and what it computed so far."""
    out = {}
    for pid in filter(str.isdigit, os.listdir('/proc')):
        with contextlib.suppress(OSError, ValueError, IndexError):
            with open('/proc/%s/stat' % pid, encoding='utf-8', errors='replace') as f:
                name, _, rest = f.read().partition('(')[2].rpartition(')')
            words = rest.split()
            out[int(pid)] = name, int(words[11]) + int(words[12])
    return out


def others(seconds=1.0):
    """How many processors' worth other programs compute now, and the names of the busiest."""
    before, theirs = ticks(), of_programs()
    time.sleep(seconds)
    after, now = ticks(), of_programs()
    whole = os.sysconf('SC_CLK_TCK') * seconds
    used = sorted(((ran - theirs[pid][1], name) for pid, (name, ran) in now.items()
                   if pid in theirs and pid != os.getpid()), reverse=True)
    return (after - before) / whole, list(dict.fromkeys(
        name for ran, name in used[:3] if ran > 0.05 * whole))


def wait_for_quiet(patience=PATIENCE, look=others):
    """What other programs still compute after that time; empty: hardly anything."""
    end = time.monotonic() + patience
    while True:
        busy, names = look()
        if busy <= QUIET:
            return ''
        told = '%.1f processors of other programs (%s)' % (
            busy, ', '.join(names) or 'not seen which')
        if time.monotonic() >= end:
            return told
        print('waiting for a quiet computer:', told, flush=True)
        time.sleep(5)


def load_failed(file):
    """Why the numbers of a load are no measurement of the server; empty: they are, or the load
    says itself why it has none."""
    load = file['loads'][0]
    # First, since requests get lost for want of these connections.
    if why := suite_page.compare.not_all_open(load) or ended_or_wrong(load):
        return why
    if load['failed']:
        return 'the load tool found: ' + ('; '.join(load['doubts']) or 'a failure')
    return suite_page.compare.nothing_answered(load)


def ended_or_wrong(load):
    """What a piece of a warm-up may not be either. One way may answer nothing in it: a cold server
    is slow, and its number is on no page."""
    if load.get('ended'):
        return 'it ended: ' + load['ended']
    wrong = sum(run['went_wrong'] for run in load['runs'])
    return '%d requests went wrong' % wrong if wrong else ''


def collector_of(program, processors):
    """Which garbage collector .NET uses for it, by the file beside the program. Empty for others,
    which have none. On one processor .NET leaves the collector for servers out."""
    told = read_json(os.path.splitext(program)[0] + '.runtimeconfig.json')
    if told is None:
        return ''
    config = told['runtimeOptions'].get('configProperties', {})
    collector = 'the garbage collector for workstations'
    if config.get('System.GC.Server'):
        collector = 'the garbage collector for servers' if processors > 1 else (
            'set to the garbage collector for servers, in whose place .NET takes the one for '
            'workstations on one processor')
    return collector


def about(noted, known):
    """The lines on a server: `noted` is what the folder has of the program that was measured,
    `known` what judged.json says of it (README.md of load/, "Who says that it is fair")."""
    if noted['collector']:
        yield noted['collector']
    yield 'started with ' + (' '.join([*('%s=%s' % each for each in noted['environment'].items()),
                                       *noted['arguments']]) or 'no settings of ours')
    if noted.get('note'):
        yield noted['note']
    same = known.get('sources') == noted['sources']
    settings = known.get('settings', 'nobody has noted its other settings')
    yield settings if same or not known else (
        'its other settings were noted for sources that have changed since: ' + settings)
    judged = known.get('judged')
    if noted['ours']:
        yield "written by vtr's own authors, who made this page too"
    if not judged:
        yield 'NOT JUDGED: nobody has said yet that it is a fair implementation'
    elif not same:
        yield 'NOT JUDGED as it is here: its sources have changed since %s judged it on %s' % (
            judged['by'], judged['on'])
    else:
        # Of vtr its libraries belong to it too, and `sources` does not see them.
        at = ', at the commit %s' % judged['commit'] if 'commit' in judged else ''
        yield 'Is it a fair implementation? Judged by %s on %s%s: %s' % (
            judged['by'], judged['on'], at, judged['says'])
        yield from ('- ' + wart for wart in judged.get('warts', ()))


def stale(name, its):
    """Why a server's program (programs.py) is not of the sources that are there; empty: it is."""
    if SERVERS[name].ours:
        return not_built(its.program)
    program = os.path.join(ROOT, its.program)
    # Its note can still be there when the program is not.
    why = built.why_not(program) or ('' if os.path.exists(program) else program + ' is not there')
    return '%s: %s' % (why, its.target) if why else ''


class Suite:
    """One folder and what is measured into it: one row of suite_rows.py. `programs` has the paths
    of those programs that are not where programs.py says, by their names there, `elsewhere` the
    names of those that were built elsewhere, and `shared` is the folder of what is the same for
    several rows."""
    piece, until_warm = warming.PIECE, staticmethod(warming.until_steady)  # of the warm-up
    settles = SHORT_WARM_UP
    trial = one_of_several = False
    contract = None  # the folder of suite_contract.py, whose notes are taken
    at_most, sought = 20, suite_page.SHARES  # seconds of a look for the rates, and of which shares

    def __init__(self, folder, division, servers, ways, starts, programs, elsewhere, given=None,
                 row=suite_rows.ROWS['browse'], shared=None):
        self.folder, self.division, self.servers, self.ways = folder, division, servers, ways
        self.shared = shared or folder
        self.tuned = given is not None
        self.starts, self.placed, self.all_elsewhere = starts, programs, elsewhere
        self.load = os.path.join(ROOT, LOAD)
        self.on_windows = LOAD == on_windows.LOAD
        self.judged = os.path.join(HERE, 'judged.json')
        self.unfound = {}  # why there are no rates of a server, which the next run looks for again
        self.take(row, given)

    def take(self, row, given=None):
        """Asks the servers for this row from now on, with these settings of theirs."""
        self.row = suite_rows.on_windows(row) if self.on_windows else row
        self.of = {name: program_of(name, row.scenario, self.on_windows) for name in self.servers}
        self.programs = {name: self.placed.get(its.name) or os.path.join(ROOT, its.program)
                         for name, its in self.of.items()}
        self.elsewhere = [name for name, its in self.of.items() if its.name in self.all_elsewhere]
        # Of the program itself: what was found for a shop is not for TechEmpower's tests.
        found = {name: (given or {}).get(its.name) for name, its in self.of.items()}
        self.notes = {name: its['note'] for name, its in found.items() if its}
        self.given = {name: {what: found[name][what] for what in PLAIN} if found[name]
                      else {'arguments': its.starts_with(len(self.division.server)),
                            'environment': {}}
                      for name, its in self.of.items()}
        # The sessions that no cache has. The longest warm-up and the search for the rates may need
        # these; the starts get as many as they will use (cold_of).
        self.cold = self.cold_for(warming.PIECE * warming.MOST + 60)

    def sessions_for(self, requests):
        """How many sessions that no cache has a start needs for so many, with some over."""
        return max(database.COLD, math.ceil(1.2 * self.row.cold * requests / 10_000) * 10_000)

    def cold_for(self, seconds):
        """For so many of full load on a server that nobody knows yet."""
        return self.sessions_for(seconds * self.row.fastest * len(self.division.server))

    def cold_of(self, names):
        """For a start, by what each server did when its rates were looked for. All servers get the
        same number, that of the one who needs the most: it is a part of the measure."""
        most = 0
        for its in filter(None, map(self.warmth_of, names)):
            # Twice the warm-up that it took, and the rows at a rate as half full ones.
            seconds = (2 * its['seconds'] + len(self.ways) * (FULL_SECONDS + 5)
                       + (1 + len(suite_page.share_rows(self.ways))) * (RATE_SECONDS + 5) / 2)
            most = max(most, seconds * max(its['rates']))
        return self.sessions_for(most)

    def warmth_of(self, name):
        """How the server warmed up before its rates were looked for; None: that was not yet."""
        return read_json(self.path('warm-up-%s.json' % name))

    def path(self, name):
        return os.path.join(self.folder, name)

    def base(self, name, turn):
        """The beginning of the names of a start's files."""
        return self.path('%s-%02d' % (name, turn + 1))

    # What does not change within a folder.

    def settings(self):
        """The measure, without the programs."""
        return {'format': FORMAT, 'a trial': self.trial, 'starts': self.starts,
                'servers': self.servers,
                'ways': self.ways, 'requests': self.row.options(CONNECTIONS),
                'warm-up': warming.RULE,
                'settings of the servers': [self.given[name] for name in self.servers],
                'processors of the server': self.division.server,
                'processors of the load tool': self.division.tool,
                'processors of the databases': self.division.databases,
                'seconds': [SHORT_WARM_UP, FULL_SECONDS, RATE_SECONDS],
                **({MACHINE_OF_DATABASES: its.settings()} if (its := place.of()) else {})}

    def of_now(self):
        """What all starts of a folder have to have in common."""
        return {**self.settings(), 'the load tool': digest(self.load),
                **{'the program of ' + name: digest(self.programs[name])
                   for name in self.servers}}

    def was_begun(self):
        """Refuses a folder of another measurement: a page never mixes two. Writes nothing."""
        now, kept = self.of_now(), read_json(self.path('suite.json'))
        if kept is None:
            if os.path.isdir(self.folder) and os.listdir(self.folder):
                raise Cannot('%s has other files, and no suite.json: take a new folder' %
                             self.folder)
            return False
        other = [name for name in sorted({*kept, *now}) if kept.get(name) != now.get(name)]
        if other:
            raise Cannot('%s was begun with another measure, and one page never mixes two. Not '
                         'the same: %s. Take a new folder, or the options that it was begun with' %
                         (self.folder, ', '.join(other)))
        return True

    def check_folder(self):
        """Raises Cannot when run() would, for what is in the folder."""
        if not self.whole():
            self.was_begun()

    def begin(self):
        if self.was_begun():
            return
        os.makedirs(self.folder, exist_ok=True)
        about_each = {name: {
            'sources': '' if name in self.elsewhere else built.sources(self.of[name].sources),
            'collector': collector_of(self.programs[name], len(self.division.server)),
            **self.given[name], 'note': self.notes.get(name, ''),
            'ours': SERVERS[name].ours} for name in self.servers}
        keep_json(self.path('programs.json'), {
            'tree': built.checked_out(), 'tuned': self.tuned, 'servers': about_each,
            'normal priority': on_windows.beside.at_normal_priority})
        keep_json(self.path('suite.json'), self.of_now())

    def spoken(self, name):
        return [way for way in self.ways if not self.not_there(name, way)]

    def not_there(self, name, way):
        return not_there(name, self.row, way, len(self.division.server))

    def speaks(self, name):
        """The ways that it has on its processors, whatever the row."""
        return SERVERS[name].speaks_on(len(self.division.server))

    def is_elsewhere(self, name):
        """Whether built.py knows nothing of it."""
        return SERVERS[name].ours or name in self.elsewhere

    def has_a_verdict(self):
        """Whether other programs could spoil what it says."""
        return self.starts > 1 and not self.trial

    # The steps.

    def look(self):
        """All that can be known to go wrong before an hour of work."""
        problems = [not_built(LOAD), *(stale(name, self.of[name]) for name in self.servers
                                       if name not in self.elsewhere)]
        if shutil.disk_usage(self.folder if os.path.isdir(self.folder) else ROOT).free < ROOM:
            problems.append('there are less than 5 GB of room on the disk')
        with open('/proc/meminfo', encoding='ascii') as f:
            free = {line.split(':')[0]: int(line.split()[1]) * 1024 for line in f}['MemAvailable']
        if free < MEMORY:
            problems.append('there is less than 3 GB of free memory')
        if any(problems):
            raise Cannot('\n  '.join(['this has to be mended first:', *filter(None, problems)]))

    def minutes(self, names):
        """What all starts of these servers take, about."""
        rows = len(self.ways) + 1 + len(suite_page.share_rows(self.ways))
        # 34 s are the fresh database and server, and what the short warm-ups add.
        each = (34 + self.cold * SESSION + (SHORT_WARM_UP + 1) * rows
                + FULL_SECONDS * len(self.ways) + RATE_SECONDS * (rows - len(self.ways)))
        return self.starts * sum(each + warming.took(
            (self.warmth_of(name) or {'seconds': warming.SHORTEST})['seconds'])
                                 for name in names) / 60

    def program_digest(self, name):
        return read_json(self.path('suite.json'))['the program of ' + name]

    def conformance_of(self, name):
        """What a note is about, apart from the ways."""
        return {'program': self.program_digest(name), 'part': self.row.part,
                'processors': self.division.server, **self.given[name]}

    def conformance_note(self, name):
        """Rows of the same part, by the same ways and settings, share it."""
        same = json.dumps([self.spoken(name), self.conformance_of(name)])
        return os.path.join(self.shared, 'conformance-%s-%s-%s.json' % (
            name, self.row.part, hashlib.sha256(same.encode()).hexdigest()[:8]))

    def asked_before(self, name):
        """The note of suite_contract.py on the same, by these ways at least; None: there is none.
        A server with settings that connections.py found has not been asked yet."""
        begin = 'conformance-%s-%s-' % (name, self.row.part)
        for file in sorted(os.listdir(self.contract)) if self.contract else ():
            if file.startswith(begin) and file.endswith('.json'):
                kept = read_json(os.path.join(self.contract, file))
                if kept['of'] == self.conformance_of(name) and set(self.spoken(name)) <= set(
                        kept['ways']):
                    return kept
        return None

    def conforms(self, name):
        """Why the server does not do what the contract says; empty: it does. Kept in the folder,
        with the output of the cases."""
        note = self.conformance_note(name)
        if (kept := read_json(note)) is None and (kept := self.asked_before(name)):
            keep_json(note, kept)
        if kept is None:
            print('%s: does it do what the contract says?' % suite_page.TITLES[name], flush=True)
            left_out = [way for way in suite_page.WAYS if way not in self.speaks(name)]
            if self.row.part == 'techempower':
                left_out += ['/' + call for call in SERVERS[name].lacks]
            with open(note.removesuffix('json') + 'txt', 'w+', encoding='utf-8') as said:
                ends = database.ends_with_us(signal.SIGTERM)
                # On the server's processors: one of them may refuse more.
                code = subprocess.run(
                    [sys.executable, os.path.join(HERE, 'conformance.py'), '--part', self.row.part,
                     '--over', ','.join(self.spoken(name)),
                     *(['--without', ','.join(left_out)] if left_out else []),
                     *(['--built-elsewhere'] if self.is_elsewhere(name) else []),
                     self.programs[name],
                     *(self.given[name]['arguments'] if self.given[name] != PLAIN else [])],
                    env={**os.environ, **self.given[name]['environment']},
                    stdout=said, stderr=said, stdin=subprocess.DEVNULL, check=False,
                    preexec_fn=lambda: (ends(), os.sched_setaffinity(0, self.division.server))
                ).returncode
                said.seek(0)
                lines = said.read().strip().splitlines()
            wrong = next((line for line in lines if line.startswith(('FAIL:', 'ERROR:'))),
                         lines[-1] if lines else 'it said nothing')
            kept = {'why': '' if code in (0, 3) else
                    'it does not do what the contract says: ' + wrong,
                    'ways': self.spoken(name), 'of': self.conformance_of(name),
                    'left out': [line for line in lines if 'not run: ' in line
                                 or line.endswith(' skipped')]}
            keep_json(note, kept)
        return kept['why']

    @contextlib.contextmanager
    def running(self, name):
        """A fresh server before fresh databases, with this program on the tool's processors.
        said-NAME.txt gets what they said: why an answer was a 503, nobody else knows."""
        speaks = self.speaks(name)
        conformance.without = [way for way in suite_page.WAYS if way not in speaks]
        allowed = os.sched_getaffinity(0)
        os.sched_setaffinity(0, self.division.server)
        try:
            if SERVERS[name].machine:
                shop = AsMachine(SERVERS[name].machine(), self.division, self.cold,
                                 self.of[name].postgres)
            else:
                shop = Measured([self.programs[name]], 'h3' if 'h3' in speaks else 'http1',
                                self.division, self.cold, self.of[name].postgres)
            shop.settings = self.given[name]['arguments']
            shop.environment = self.given[name]['environment']
            try:
                shop.start()
                os.sched_setaffinity(0, self.division.tool)
                yield shop
            finally:
                try:
                    if words := shop.words():
                        with open(self.path('said-%s.txt' % name), 'a', encoding='utf-8') as f:
                            f.write('== a start that ended at %s\n%s\n' % (time.ctime(), words))
                finally:
                    shop.stop()
        finally:
            os.sched_setaffinity(0, allowed)

    def ask(self, name, shop, way, said, *options):
        """The load tool's exit status."""
        return self.call_load(shop, way, said, [
            *self.row.options(CONNECTIONS), '--runs', '1',
            '--threads', str(len(self.division.tool)),
            *(['--built-elsewhere'] if self.is_elsewhere(name) else []), *options])

    def call_load(self, shop, way, said, options, patience=None):
        """The load tool's exit status. Every call of it goes through here, and every start of a
        server through running(). Raises subprocess.TimeoutExpired."""
        if self.on_windows:
            return on_windows.call_load(self.load, self.division.tool,
                                        [*shop.address(way), *options], said, patience)
        return subprocess.run([self.load, *shop.address(way), *options], stdout=said, stderr=said,
                              stdin=subprocess.DEVNULL, check=False, timeout=patience,
                              preexec_fn=database.ends_with_us(signal.SIGKILL)).returncode

    def strayed(self, shop):
        """Whether a thread of the server may run on processors that it was not given."""
        if self.on_windows:
            return shop.server.strays() != 0
        return bool(processors.strays(shop.server.pid, set(self.division.server)))

    def warm(self, name, shop, ways, base):
        """Puts full load on the server, by all these ways at once, until it no longer gets faster
        by it, and says how that went (warming.py). HTTPS runs code that HTTP/1.1 never ran, so
        each way needs it. BASE-warm-up-WAY.txt gets what the load tool says."""
        # Thousands of connections by each way, made anew for each piece, would leave the server no
        # time for its answers. The code is the same for a few.
        fewer = ['--connections', str(CONNECTIONS)] if self.row.connections > CONNECTIONS else []

        def one(way):
            file, text = self.path('warming-%s.json' % way), '%s-warm-up-%s.txt' % (base, way)
            remove(file)
            with open(text, 'a', encoding='utf-8') as said:
                self.ask(name, shop, way, said, '--warm-up', '0',
                         '--seconds', str(self.piece), '--result', file, *fewer)
            why = 'there was no result: ' + last_line(text)
            if os.path.exists(file):
                load = readable.read(file)['loads'][0]
                remove(file)
                # Not whether the work was kept: beside another load that cannot be told.
                why = ended_or_wrong(load) or ('' if load['runs'] else 'no run ended')
            if why:
                raise Cannot('while it warmed up by %s, %s' % (suite_page.WAYS[way], why))
            return (load['runs'][0]['done_in_time'] / self.piece,
                    'the tool stood in line' in load['doubts'])

        def piece():
            done = list(together.map(one, ways))
            return round(sum(rate for rate, _ in done)), any(waited for _, waited in done)
        remove(*('%s-warm-up-%s.txt' % (base, way) for way in ways))
        with concurrent.futures.ThreadPoolExecutor(len(ways)) as together:
            return self.until_warm(piece)

    def rates_of(self, name):
        """At which rates the server uses each share of its processors: {way: {share: rate or why
        there is none}}."""
        note = self.path('rates-%s.json' % name)
        if (kept := read_json(note)) is None:
            print('%s: at which rates does it use 25, 50 and 75 %% of its processors?' %
                  suite_page.TITLES[name], flush=True)
            with self.running(name) as shop:
                keep_json(self.path('warm-up-%s.json' % name),
                          self.warm(name, shop, self.spoken(name), self.path('found-' + name)))
                kept = {way: self.rates_by_way(name, shop, way) for way in self.spoken(name)}
            keep_json(note, kept)
        return kept

    def rates_by_way(self, name, shop, way):
        """{share: rate or why there is none}, of a warm server."""
        result, text = (self.path('found-%s-%s.%s' % (name, way, end)) for end in ('json', 'txt'))
        remove(result, text)
        with open(text, 'w', encoding='utf-8') as said:
            self.ask(name, shop, way, said, '--warm-up', str(self.settles), '--seconds',
                     str(min(5, self.at_most)),
                     # All starts use these rates, and an uneven server's need more looks.
                     '--seconds-at-most', str(self.at_most),
                     '--server-cpu', ','.join(map(str, self.sought)), '--result', result)
        if not os.path.exists(result):
            raise Cannot('the rates of %s by %s were not found: %s' % (
                name, suite_page.WAYS[way], last_line(text)))
        return {str(load['asked']['server_cpu']):
                round(load['asked']['rate']) if load['runs'] and not load['missing']
                else load['missing'] if load['missing'].startswith(suite_page.NOT_REACHED)
                else 'no rate was found: ' + (load['missing'] or 'no run ended')
                for load in readable.read(result)['loads']}

    def connections_at(self, name, way, share):
        """How many the server had when its rate for this share was found. A server that waits gets
        more than the row has (load/share.hpp), and would wait again with fewer."""
        found = self.path('found-%s-%s.json' % (name, way))
        loads = readable.read(found)['loads'] if os.path.exists(found) else []
        return next((load['asked']['connections'] for load in loads
                     if load['asked']['server_cpu'] == int(share)),
                    self.row.connections or CONNECTIONS)

    def common(self, rates):
        """The one rate for all and its connections, the same for all: as many as any of them had at
        the highest share that was found for it. None without a rate."""
        by, its = suite_page.rates_by(self.ways), self.of_the_main_way(rates)
        if not (found := suite_page.common_of(its)):
            return None
        return found[0], max(
            self.connections_at(name, by, max(shares, key=int)) for name, all_of_it in its.items()
            if (shares := [share for share, rate in all_of_it.items() if isinstance(rate, int)]))

    def rows_of(self, name, rates, common):
        """What a start of the server is asked: [(row, way, (rate, connections) or None)]."""
        by = suite_page.rates_by(self.spoken(name))
        rows = [(way, way, None) for way in self.spoken(name)]
        if common and by == suite_page.rates_by(self.ways):
            rows.append((suite_page.COMMON, by, common))
        return rows + [(suite_page.share_row(int(share), way), way,
                        (rate, self.connections_at(name, way, share)))
                       for way, found in rates.items()
                       for share, rate in found.items() if isinstance(rate, int)]

    def one_start(self, name, turn, rows):
        """Its note: {'failed': why, 'busy': who}, or None when it was made before."""
        base = self.base(name, turn)
        if os.path.exists(base + '.json'):
            return None
        for row, _, _ in rows:  # of one that was broken off
            remove('%s-%s.json' % (base, row), '%s-%s.txt' % (base, row))
        note = {'failed': '', 'busy': wait_for_quiet(PATIENCE if self.has_a_verdict() else 0)}
        # Another row is the first one in each turn: what the rows before it have left in the
        # database falls on all alike.
        first = turn % len(rows)
        try:
            with self.running(name) as shop:
                note['warm-up'] = self.warm(name, shop, self.spoken(name), base)
                for row, way, rate in rows[first:] + rows[:first]:
                    if why := self.one_row(name, shop, '%s-%s' % (base, row), way, rate):
                        note['failed'] = why
                        break
                if not note['failed'] and self.strayed(shop):
                    note['failed'] = 'a thread of it left its processors'
        except database.Missing as why:
            note['failed'] = 'it did not start: %s' % str(why).splitlines()[0]
        except Cannot as why:
            note['failed'] = str(why)
        keep_json(base + '.json', note)
        return note

    def seconds_of(self, rate):
        """How long a row is measured."""
        return RATE_SECONDS if rate else FULL_SECONDS

    def one_row(self, name, shop, file, way, rate):
        """Why it failed; empty: it did not. `rate` is as in rows_of()."""
        with open(file + '.txt', 'w', encoding='utf-8') as said:
            self.ask(name, shop, way, said, '--warm-up', str(self.settles), '--seconds',
                     str(self.seconds_of(rate)),
                     *(['--rate', str(rate[0]), '--connections', str(rate[1])] if rate else []),
                     '--result', file + '.json')
        if not os.path.exists(file + '.json'):
            return 'there was no result: ' + last_line(file + '.txt')
        return load_failed(readable.read(file + '.json'))

    def one_turn(self, turn, rows):
        """A start of each server that is not there yet."""
        names = list(rows)
        for name in names if turn % 2 == 0 else names[::-1]:
            begun = time.monotonic()
            note = self.one_start(name, turn, rows[name])
            if note is not None:
                print('%s, start %d of %d: %s, %.0f s' % (
                    suite_page.TITLES[name], turn + 1, self.starts,
                    'FAILED, ' + note['failed'] if note['failed'] else self.told(name, turn),
                    time.monotonic() - begun), flush=True)

    def told(self, name, turn):
        """The requests a second of a start, for who watches."""
        way = self.spoken(name)[0]
        load = readable.read('%s-%s.json' % (self.base(name, turn), way))['loads'][0]
        warm = read_json(self.base(name, turn) + '.json')['warm-up']
        return '%s requests a second by %s after %d s of warm-up%s' % (
            suite_page.compare.rate_text(suite_page.compare.Side([load]).rates()[0]),
            suite_page.WAYS[way], warm['seconds'],
            '' if warm['steady'] else ', STILL GETTING FASTER')

    def set_aside(self, turn, names):
        """Moves a turn away that is repeated, of all servers, so that they still take turns."""
        os.makedirs(self.path('failed'), exist_ok=True)
        for name in names:
            its = os.path.basename(self.base(name, turn))
            if note := self.note_of(name, turn):
                keep_json(self.base(name, turn) + '.json', note)  # with the reason, for the page
            for file in os.listdir(self.folder):
                if file.startswith((its + '-', its + '.')):
                    os.rename(self.path(file), os.path.join(self.path('failed'), file))

    def measure(self, rows):
        """All starts that are not there yet, of the servers in `rows`."""
        for turn in range(self.starts):
            self.one_turn(turn, rows)
        for turn in range(self.starts):
            if any((self.note_of(name, turn) or {}).get('failed') for name in rows) and not any(
                       os.path.exists(os.path.join(self.path('failed'), os.path.basename(
                           self.base(name, turn)) + '.json')) for name in rows):
                print('Turn %d is repeated, since a server failed in it.' % (turn + 1), flush=True)
                self.set_aside(turn, rows)
            self.one_turn(turn, rows)

    def kept(self):
        """What the folder holds, for the page."""
        connections = self.row.connections or CONNECTIONS
        out = suite_page.Kept(self.servers, self.ways, self.division.text(), connections,
                              self.row)
        judged, programs = read_json(self.judged) or {}, read_json(self.path('programs.json'))
        out.tree, out.tuned = programs['tree'], programs.get('tuned', False)
        out.trial = self.trial
        rates = {name: read_json(self.path('rates-%s.json' % name)) or {} for name in self.servers}
        out.common = suite_page.common_of(self.of_the_main_way(rates))
        for name in self.servers:
            for way in self.ways:
                if why := self.not_there(name, way):
                    out.without[name, way] = why
            its = read_json(self.conformance_note(name))
            if its and its['why']:
                out.without[name, None] = its['why']
            elif name in self.unfound:
                out.without[name, None] = self.unfound[name]
            for way, found in rates[name].items():
                for share, rate in found.items():
                    if not isinstance(rate, int):
                        out.without[name, suite_page.share_row(int(share), way)] = rate
            out.starts[name] = [self.start_of(name, turn) for turn in range(self.starts)]
            for turn in range(self.starts):
                old = read_json(self.path('failed/%s.json' % os.path.basename(
                    self.base(name, turn))))
                if old and old['failed']:
                    out.repeated.append('%s %d: %s' % (suite_page.TITLES[name], turn + 1,
                                                       old['failed']))
            out.about[name] = list(about(programs['servers'][name],
                                         {} if name in self.elsewhere else
                                         judged.get(self.of[name].name, {})))
        more = ['%s, %s %% by %s: %d' % (suite_page.TITLES[name], share, suite_page.WAYS[way], took)
                for name in self.servers for way, found in rates[name].items()
                for share, rate in found.items() if isinstance(rate, int)
                and (took := self.connections_at(name, way, share)) > connections]
        if more:
            out.said.append(
                'With %d connections a server waited for its next request before it used these '
                'shares of its processors, so it had more there: %s.' % (
                    connections, '; '.join(more)))
        if (common := self.common(rates)) and common[1] > connections:
            out.said.append('At the one rate for all each server had %d.' % common[1])
        if its := place.of():
            out.said.append(its.text())
        elif self.on_windows:
            out.said.append(on_windows.PLACE)
        # Of the start of this folder, not of today.
        if self.on_windows and programs.get('normal priority'):
            out.said.append(on_windows.PRIORITY)
        if self.elsewhere:
            out.said.append('Built elsewhere, so nothing here knows its sources: %s.' % ', '.join(
                suite_page.TITLES[name] for name in self.elsewhere))
        return out

    def rows_in(self, name, turn):
        """{row: the file of the load tool} of a start, one after the other."""
        begin = os.path.basename(self.base(name, turn)) + '-'
        for file in sorted(os.listdir(self.folder)):
            if file.startswith(begin) and file.endswith('.json'):
                yield file[len(begin):-len('.json')], readable.read(self.path(file))

    def note_of(self, name, turn):
        """What one_start() has kept of a start; None: it was not made yet. An earlier commit kept
        one in which nothing was answered in time as a good one: it has failed too."""
        note = read_json(self.base(name, turn) + '.json')
        if note and not note['failed']:
            with contextlib.suppress(readable.Unreadable):  # whoever reads the row tells it
                note['failed'] = next(filter(None, (
                    load_failed(file) for _, file in self.rows_in(name, turn))), '')
        return note

    def start_of(self, name, turn):
        note = self.note_of(name, turn)
        return note and {**note, 'rows': dict(self.rows_in(name, turn))}

    def whole(self):
        """Whether nothing is left to measure, so that no program is needed."""
        kept, asked = read_json(self.path('suite.json')) or {}, self.settings()
        where = MACHINE_OF_DATABASES
        return asked.items() <= kept.items() and kept.get(where) == asked.get(where) and all(
            (self.note_of(name, turn) or {'failed': 'not there'})['failed'] == ''
            for name in self.servers for turn in range(self.starts))

    def run(self):
        """Whether each row has a number."""
        if not self.whole():
            self.look()
            self.begin()
            print(self.division.text())
            if self.has_a_verdict() and self.starts < suite_page.ENOUGH:
                print('THE PAGE WILL NOT SAY WHO IS FASTER: that takes --starts %d or more.' %
                      suite_page.ENOUGH, flush=True)
            with (lock.measuring('the baseline', max_load=2.0, wait=PATIENCE)
                  if self.has_a_verdict() else contextlib.nullcontext()):
                names = [name for name in self.servers
                         if self.spoken(name) and not self.conforms(name)]
                rates = {}
                for name in names:
                    try:
                        rates[name] = self.rates_of(name)
                    except (Cannot, database.Missing) as why:  # the others are measured
                        self.unfound[name] = str(why).splitlines()[0]
                        print('%s is left out: %s' % (suite_page.TITLES[name], why), flush=True)
                names = list(rates)
                common = self.common(rates)
                self.cold = self.cold_of(names)
                print('%d starts, about %.1f minutes when none is there yet' % (
                    self.starts * len(names), self.minutes(names)), flush=True)
                self.measure({name: self.rows_of(name, rates[name], common) for name in names})
        return self.write_page()

    def of_the_main_way(self, rates):
        return {name: its.get(suite_page.rates_by(self.ways), {}) for name, its in rates.items()}

    def write_page(self):
        kept = self.kept()
        text = '\n'.join(suite_page.page(kept)) + '\n'
        with open(self.path('page.txt'), 'w', encoding='utf-8') as f:
            f.write(text)
        rows = [*self.ways, suite_page.COMMON, *suite_page.share_rows(self.ways)]
        whole = not any(why and not why.startswith(suite_page.NOT_REACHED)
                        for name in self.servers for row in rows if not self.excused(name, row)
                        for why in [kept.why_not(name, row)])
        # Among several rows only one with a fault is printed whole.
        print('%sThe page is in %s.' % (
            '' if whole and self.one_of_several else '\n%s\n' % text, self.path('page.txt')))
        return whole

    def excused(self, name, row):
        """Whether the exit status leaves a row out that has no number."""
        return False


class Trial(Suite):
    """The same path from the start to the page with short loads, to see whether it works.
    What takes minutes is left out, or done once: where `searches` is set one rate is looked for,
    by one way for each server, on a server that warmed up by the rule. What the contract says is
    asked when the folder of suite_contract.py is given, and this has not been asked."""
    piece, settles, trial, at_most, sought = 2, 0, True, 2, (50,)
    held = {'25': 20, '50': 40, '75': 60}  # rates that each server holds, also at `login`
    most_pieces = 5  # one more than the rule needs at least
    searches = warms_by_the_rule = False

    def until_warm(self, piece):
        if self.warms_by_the_rule:
            return warming.until_steady(piece, self.piece, self.most_pieces)
        rate, disturbed = piece()
        return {'seconds': self.piece, 'steady': True, 'rate': rate, 'disturbed': disturbed,
                'rates': [rate]}

    def conforms(self, name):
        return super().conforms(name) if self.contract else ''

    def excused(self, name, row):
        """What the server is known not to have is no fault that a trial has found."""
        way = row.partition('-')[2] or row  # of share25-h2c, and of h2c
        return not self.spoken(name) or way in self.ways and bool(self.not_there(name, way))

    def rates_of(self, name):
        """Those that were found by one way, and for the others what each server holds. On a busy
        computer a share can have no rate: that is told, and is no fault."""
        spoken = self.spoken(name)
        out = {way: dict(self.held) for way in spoken}
        if not self.searches:
            return out
        way, note = spoken[self.servers.index(name) % len(spoken)], self.path(
            'found-%s.json' % name)
        if (found := read_json(note)) is None:
            print('%s: at which rate does it use 50 %% of its processors, by %s?' % (
                suite_page.TITLES[name], suite_page.WAYS[way]), flush=True)
            for_all, self.cold, self.warms_by_the_rule = self.cold, self.cold_for(45), True
            try:
                with self.running(name) as shop:
                    keep_json(self.path('warm-up-%s.json' % name),
                              self.warm(name, shop, spoken, self.path('found-' + name)))
                    found = self.rates_by_way(name, shop, way)
            finally:
                self.cold, self.warms_by_the_rule = for_all, False
            keep_json(note, found)
            print('  ' + ', '.join('%s %%: %s' % one for one in found.items()), flush=True)
        out[way].update((share, rate) for share, rate in found.items() if isinstance(rate, int))
        return out

    def seconds_of(self, rate):
        return suite_rows.seconds_to_try(self.row.connections)

    def minutes(self, names):
        many = len(self.ways) + 1 + len(suite_page.share_rows(self.ways))
        return self.starts * len(names) * (10 + many * (1 + self.seconds_of(0))) / 60

    def measure(self, rows):
        for turn in range(self.starts):
            self.set_aside(turn, [
                name for name in rows  # of an earlier command
                if (self.note_of(name, turn) or {}).get('failed')])
            self.one_turn(turn, rows)


class Rows:
    """Several rows, each a Suite in a folder of its own, and a page that has the beginnings of
    theirs. `made` has them by name."""

    def __init__(self, folder, made):
        self.folder, self.made = folder, made

    def check_folder(self):
        for its in self.made.values():
            its.check_folder()

    def run(self):
        """Whether each row has all its numbers. What keeps one from beginning is told, and the
        others are measured all the same."""
        for its in self.made.values():
            if not its.whole():
                its.look()  # before the first hour of work, not after it
        os.makedirs(self.folder, exist_ok=True)
        whole, out = True, []
        for name, its in self.made.items():
            its.one_of_several = len(self.made) > 1
            print('== %s' % its.row.title, flush=True)
            try:
                whole = its.run() and whole
                out += ['%s (%s):' % (its.row.title, its.path('page.txt')),
                        *('  ' + line for line in suite_page.beginning(its.kept())), '']
            except (Cannot, database.Missing, readable.Unreadable) as why:
                print('%s was not measured: %s' % (name, why), flush=True)
                out += ['%s was not measured: %s' % (its.row.title, why), '']
                whole = False
        text = '\n'.join(out)
        with open(os.path.join(self.folder, 'page.txt'), 'w', encoding='utf-8') as f:
            f.write(text)
        print('\n%sThe page is in %s.' % (text, os.path.join(self.folder, 'page.txt')))
        return whole


def settings_in(name, division, servers):
    """What the file of --settings, as connections.py writes it, has: by a program's name in
    programs.py {'arguments': [text], 'environment': {name: text}, 'note': text for the page or ''}.
    The best settings depend on the division, so the file has its own."""
    given = read_json(name)
    if given is None:
        raise Cannot('--settings: there is no file %s' % name)

    def texts(them):
        return all(isinstance(each, str) for each in them)

    def right(its):
        return (isinstance(its, dict) and set(its) == {*PLAIN, 'note'}
                and isinstance(its['note'], str)
                and isinstance(its['arguments'], list) and texts(its['arguments'])
                and isinstance(its['environment'], dict) and texts(its['environment'].values()))
    if (not isinstance(given, dict) or set(given) != {'division', 'servers'}
            or not isinstance(given['servers'], dict)
            or not all(program in (*SERVERS, *programs_of.LOOKED_FOR) and right(its)
                       for program, its in given['servers'].items())):
        raise Cannot('%s is not a file of connections.py: it has "division", three lists of '
                     'processors, and "servers", where each of %s has "arguments", "environment" '
                     'and "note"' % (name, ', '.join(SERVERS)))
    ours = [division.server, division.tool, division.databases]
    if given['division'] != ours:
        raise Cannot('%s was found with the server, the load tool and the databases on processors '
                     '%s, and here they are on %s: look again with this --division' % (
                         name, given['division'], ours))
    wanted = [*servers, *(name for name in map(programs_of.found_as, servers)
                          if name in programs_of.LOOKED_FOR)]
    if missing := [name for name in wanted if name not in given['servers']]:
        raise Cannot('%s has no settings for %s: look for them too, or leave it out with '
                     '--servers' % (name, ', '.join(missing)))
    return given['servers']


def names_of(text, known, option):
    names = text.split(',')
    if not set(names) <= set(known) or len(set(names)) != len(names):
        raise Cannot('--%s takes some of %s, each once, with a comma between them' % (
            option, ', '.join(known)))
    return names


def options_of(about_it):
    """The options that suite_long.py has too."""
    parser = argparse.ArgumentParser(description=about_it,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', metavar='FOLDER')
    parser.add_argument('--division', metavar='SERVER/TOOL/DATABASES')
    parser.add_argument('--servers', default=','.join(SERVERS))
    parser.add_argument('--program', action='append', default=[], metavar='SERVER=PATH',
                        help='a server that was built elsewhere')
    parser.add_argument('--settings', metavar='FILE',
                        help='the arguments and environment of each server, as JSON')
    parser.add_argument('--windows', action='store_true',
                        help='the servers and the load tool are programs of Windows')
    place.add_option(parser)
    return parser


def placed_by(words):
    """What the options --program say: {name of programs.py: path}."""
    known = {program_of(name, scenario, False).name for name in SERVERS
             for scenario in ('browse', 'json')}
    programs = {}
    for each in words:
        name, _, path = each.partition('=')
        if name not in known or not os.path.isfile(path):
            raise Cannot('--program takes one of %s and its file, as tokio=/a/folder/shop. The '
                         "rows of TechEmpower's tests are answered by the programs with that name"
                         % ', '.join(sorted(known)))
        programs[name] = os.path.abspath(path)
    return programs


def made_of(said):
    """What both take of those options: the folder, the division, the servers, the programs that
    were built elsewhere, and the servers' settings."""
    if said.windows:
        take_windows()
    programs = placed_by(said.program)
    division = Division(said.division, one_of_each_core(os.sched_getaffinity(0)))
    servers = names_of(said.servers, SERVERS, 'servers')
    given = settings_in(said.settings, division, servers) if said.settings else None
    place.take(said.databases, said.windows)
    return {'folder': os.path.abspath(said.folder), 'division': division, 'servers': servers,
            'programs': programs, 'elsewhere': list(programs), 'given': given}


def asked_for(words):
    parser = options_of(__doc__)
    parser.add_argument('--ways', default=','.join(suite_page.WAYS))
    parser.add_argument('--starts', type=int, help='10, and 1 with --try')
    parser.add_argument('--rows', help='all, or some of these, each in a folder of its own: ' +
                        ', '.join(suite_rows.ROWS))
    parser.add_argument('--contract', metavar='FOLDER',
                        help='of suite_contract.py: what it asked is not asked again')
    parser.add_argument('--try', action='store_true', dest='trial',
                        help='one start with loads of a second: whether it works')
    said = parser.parse_args(words)
    kind, starts = (Trial, 1) if said.trial else (Suite, 10)
    on_windows.beside.at_normal_priority = said.windows and not said.trial
    starts = starts if said.starts is None else said.starts
    if starts < 1:
        raise Cannot('--starts takes 1 or more')
    if said.contract and not os.path.isdir(said.contract):
        raise Cannot('--contract: there is no folder %s' % said.contract)
    ways, both = names_of(said.ways, suite_page.WAYS, 'ways'), made_of(said)
    if said.rows is None:
        its = kind(ways=ways, starts=starts, **both)
        its.contract, its.searches = said.contract, True
        return its
    folder, made, parts = both.pop('folder'), {}, set()
    rows = ','.join(suite_rows.ROWS) if said.rows == 'all' else said.rows
    for name in names_of(rows, suite_rows.ROWS, 'rows'):
        row = suite_rows.ROWS[name]
        its = [way for way in ways if way in row.ways]
        if not its:
            raise Cannot('--rows: %s is measured by %s alone' % (name, ', '.join(row.ways)))
        made[name] = kind(os.path.join(folder, name), ways=its, starts=starts, row=row,
                          shared=folder, **both)
        made[name].contract = said.contract
        made[name].searches = row.part not in parts  # in a trial: once for each program
        parts.add(row.part)
    return Rows(folder, made)


def main(asked=asked_for):
    """`asked` makes a Suite of the words."""
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        return 0 if asked(sys.argv[1:]).run() else 1
    except (Cannot, database.Missing, readable.Unreadable, lock.Busy) as why:
        print('suite: %s' % why, file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print('\nsuite: ended by you. What is measured is kept, and the same command goes on.',
              file=sys.stderr)
        return 130


if __name__ == '__main__':
    sys.exit(main())
