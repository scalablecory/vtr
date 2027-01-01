#!/usr/bin/env python3
"""Tries everything that the suite can measure once, for a second or two each, and says in one table
what works. Its numbers mean nothing: it is for a busy computer, before anybody measures.

  suite_check.py FOLDER                                  # all of it, in a quarter of an hour or so
  suite_check.py FOLDER --servers tokio --ways h2,h3     # a part of it
  suite_check.py FOLDER --rows me,buy,connections        # some rows; --list says which there are
  suite_check.py FOLDER --windows --databases vtr-databases
                                     # servers and load tool on Windows, PostgreSQL and memcached as
                                     # a machine on Hyper-V (machine/README.md); it holds two sets
                                     # of them, so two servers are tried at a time
  suite_check.py FOLDER --hyperv --databases vtr-databases
                                     # vtr's shop as another machine there
  taskset -c 0-31 suite_check.py FOLDER --hyperv --databases vtr-databases --rows shares-eight
                  --tool-threads 6   # at shares of 8 processors, which takes 14 cores; without
                                     # --rows this row is not tried
  suite_check.py FOLDER --again 10 --servers tokio --rows me --ways h2
                                     # one cell for ten minutes or up to the first fault (again.py)

--hyperv adds a column to the table for Windows. Such a machine says itself how much it computes.
How much memory it uses cannot be seen from outside, so its cells do not ask for that.

A cell works when the load tool got right answers alone, the database has the work that was
answered, P50, P90 and P99 are there, and so are the server's and the databases' processors and
memory. A set rate was held, and a share of the server's processors is the one that was asked for,
within 2.5 points at 25 % and 5 at 50 and 75 % (share_may_move() of load/steady_rate.hpp). What
misses is tried once more, since other programs can be in the way, and its text says what was asked
for and what was measured. Before a second look for a share the server gets full load until it no
longer becomes faster, since .NET compiles its code again for the first minute or two. Its run then
takes 4 seconds, or up to 20 when the server computes unevenly; the page has both tries. A server
that only waited gets more connections, up to 512, and the page names them. On Windows the shares
are tried at normal priority when --servers has one name, and all else at a low one without
--normal-priority. A request that got its answer late is no fault, and one that never got it is: the
load tool waits for them after the end, as long as answers come (load/README.md). What is there from
an earlier run of the same folder stays in the table, until it is tried again.

The servers run beside each other, each before databases of its own (folders check-SERVER in the one
of database.py, made once). What a server is known not to have (suite_servers.py) is no cell, and
stands below the table with its reason. A cell of shares has two more words than "ok"
(share_cell.py): "1 of 3" when the server is full with the first, and "open" when its share moves so
much that no such run tells anything. For an open cell of a program the page has the command that
asks it again, in another folder.

It ends with 0 without a fault, when every cell was tried that was asked for (?: it was not) and no
more than 5 shares of the programs are open.
"""
import argparse
import concurrent.futures
import contextlib
import functools
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import textwrap
import time
import traceback

import again as again_and_again
import database
import evenly
import readable
import suite  # which knows the folder of `place`
import place  # noqa: I001
import share_cell
import suite_page
import suite_rows
import warming

compare = suite_page.compare
WAYS = suite_page.WAYS
SHARES = ','.join(map(str, suite_page.SHARES))
CONNECTIONS = 32
# An answer of a machine on Hyper-V passes the switch, and with 32 under way the machine waited for
# them: it was 36 to 67 % full.
TO_FILL_A_MACHINE = 128
MOST_THREADS = 3  # of the load tool, one on each of its processors, without --tool-threads
COUNTED = (  # the differences are measured in servers/vtr/README.md
    'A machine counts itself how busy its processors are. Hyper-V counted 2 to 8 points more at',
    'set rates, and Linux under KVM 14 more at a low one and 11 less at full load. Its shares are',
    'of a call that it answers alone, without a database, and not of `me`. So they are not to be',
    'compared with the shares of a program on Linux or Windows.')
IN_WSL = (  # 1,700 requests a second took 0.2 s of each, and the machine said 0.25 to 0.76
    'A machine in WSL takes the time in which it waits for its processor for work of its own. QEMU',
    'itself and every other program there make it wait, so its shares move while its work does',
    'not, and a share that missed says nothing of the image when the computer is busy. Its port',
    'in WSL lets one new connection wait: some of many at once are asked for again, a second later',
    "or more, so a longest time of 1 to 3 s can be that and not the server's.")
YET = 'cannot be asked: '  # said of a cell that the server is known not to have; it is no fault
PATIENCE = 90  # seconds for one call of the load tool, but for the search of the shares
LOOKS = 14  # at most for a share; then two of four times the length (most_looks in load/share.hpp)
LONGEST_LOOK = 2  # seconds (look_seconds in load/shares.cpp); shorter when the run is
# The seconds of a run at a share that missed its mark. A runtime computes unevenly: ASP.NET Core,
# warm and at one rate, was some 4 points off from one second to the next. The load tool reckons
# from its looks how long the run has to be for that (load/steady_rate.hpp).
SECOND_TRY, SECOND_TRY_AT_MOST = 4, 20
MORE_LOOKS, LONGER_LOOKS = 8, 5  # at most for that (enough_looks and longer_looks there)
# What stands beside the cell of a row and way: all tries of the shares that were looked for again,
# how far they moved (share_cell.moved()), and with how many connections, when it took more.
AGAIN, MOVED, TOOK = '%s %s, looked for again', '%s %s, moved', '%s %s, connections'
EVENLY = '%s %s, evenly'  # evenly.lines_of(), of a machine
TRIAL = 'a trial'  # trial_of(), of a machine's cells
MOST_CONNECTIONS = 2000  # of a trial: as many as the row `connections` has
OF_EACH_CORE = '%s %s, frames of each core'  # what the machine said that answered this cell
SIDE_BY_SIDE = (
    'The servers ran beside each other, at a low priority of Windows, which can keep one from a',
    'share. With one name in --servers it is alone, and its shares are tried at normal priority.')
# Seconds from one look to the next: the connections are made anew. When the first packet of one is
# lost, HTTP/3 has it after five.
BETWEEN, BETWEEN_H3 = 2, 6
# What the load tool doubts that is a fault and no busy computer.
FAULTS = ('connections ended with an error', 'the server broke a rule', 'at most ')
TOOL_WAITED = share_cell.TOOL_WAITED
WORDS = textwrap.wrap(
    'ok: right answers alone, the database has the work, and P50, P90, P99, processors and memory '
    'are there. 1 of 3: of the three shares the server reached one, and is full with it, or the '
    'way to its machine is, or the load tool with its --tool-threads, or nobody was: that is a '
    'result, and no fault. open: its share moves '
    'too much by itself for these runs to tell anything. A number alone: a fault. ?: not tried '
    'yet. -: no cell. The measured numbers themselves mean nothing.', 96)


class Hung(Exception):
    """The load tool did not end. It is not tried again, since each try takes minutes."""


class NoResult(Exception):
    """The load tool ended without a file, with what it complained of."""


def steps_from(connections):
    """How often the load tool can give a server that waits more of them (load/share.hpp)."""
    steps = 0
    while connections < 512:
        connections, steps = min(4 * connections, 512), steps + 1
    return steps


class Row:
    """`asked` is a row of suite_rows.py, and `more` are options of the load tool beside its own.
    `on` is how many processors the server has, and `ways` are those that it is tried by, for so
    many `seconds`. `connections` is for an `asked` that does not say it, and with `fills` the
    load tool has a thread on each of its processors."""

    def __init__(self, asked, *more, title='%s', on=1, ways=None, seconds=1,
                 connections=CONNECTIONS, fills=False):
        self.title = title.replace('%s', asked.title)
        self.asked, self.on, self.seconds = asked, on, seconds
        self.ways = asked.ways if ways is None else ways
        self.more, self.connections, self.fills = more, connections, fills
        self.at_most = None  # seconds of a run that gets longer (lasting())

    @property
    def options(self):
        return [*self.asked.options(self.connections), *self.more]

    @property
    def shares(self):
        """Whether it is at shares of the server's processors."""
        return '--server-cpu' in self.more

    def patience(self, way, shares=len(suite_page.SHARES), machine=False):
        """The seconds after which the load tool hangs, that looks for so many shares, of a machine
        without an operating system or of a program."""
        if not self.shares:
            return PATIENCE
        # At full load twice; for each share the short looks, two longer ones and the run.
        look = min(self.seconds, LONGEST_LOOK)
        short, long, run = LOOKS, 2, self.seconds
        # A server that waits gets more connections, and with each number the search can begin anew.
        # Their first look is measured after a second.
        again = steps_from(self.connections)
        loads = (2 + short + long) * again
        seconds = (1 + 2 * look + short * look + long * 4 * look) * again
        if machine:
            # With each number, the first one too, it is looked at for longer, once and after a
            # second, and the search begins anew (look_longer() in load/shares.cpp).
            loads += (1 + short + long) * (again + 1)
            seconds += (1 + 4 * look + short * look + long * 4 * look) * (again + 1)
        if self.at_most:
            short, long, run = short + MORE_LOOKS, long + LONGER_LOOKS, self.at_most
        loads += 2 + shares * (short + long + 1)
        seconds += 2 * look + shares * (short * look + long * 4 * look + run)
        return seconds + loads * (BETWEEN_H3 if way == 'h3' else BETWEEN)

    def lasting(self, seconds, at_most):
        """The same for so many seconds, or up to `at_most` when the share moves by itself."""
        out = Row(self.asked, *self.more, '--seconds-at-most', str(at_most), on=self.on,
                  ways=self.ways, seconds=seconds, connections=self.connections, fills=self.fills)
        out.at_most = at_most
        return out

    def full(self):
        """Full load by the same calls, for a piece of a warm-up."""
        return Row(self.asked, on=self.on, ways=self.ways, seconds=warming.PIECE,
                   connections=self.connections, fills=self.fills)


def rows_of(asked):
    """All that is tried, by name: each row that suite.py measures, and those at a set rate."""
    alone = {name: Row(its, seconds=suite_rows.seconds_to_try(its.connections))
             for name, its in asked.items()}
    out = {
        **{name: its for name, its in alone.items() if name == its.asked.scenario},
        **{name + '-rate': Row(its, '--rate', '200', title='%s, 200 a second')
           for name, its in asked.items() if name == its.scenario and name != 'login'},
        # `me` asks the databases least: three servers share theirs here, and could not get to
        # 75 %. The search takes half a minute for each way.
        'shares': Row(asked['me'], '--server-cpu', SHARES, title='%s at ' + SHARES + ' %'),
        # The most connections are the last of their start: a server may still answer them when the
        # load has gone.
        **dict(sorted(((name, its) for name, its in alone.items() if name != its.asked.scenario),
                      key=lambda each: each[1].asked.connections * (each[1].asked.at_once == 1)))}
    return {**out,
            'two': Row(asked['browse'], title='%s, 2 processors', on=2),
            'two-rate': Row(asked['browse'], '--rate', '200', title='the same, 200 a second',
                            on=2),
            # Three servers beside each other have two processors each: it is a machine's row.
            **{name: Row(asked['me'], '--server-cpu', SHARES, ways=(), on=on,
                         title='%%s at %s %%, %d processors' % (SHARES, on))
               for name, on in (('shares-four', 4), ('shares-eight', 8))}}


ROWS = rows_of(suite_rows.ROWS)
# What is tried without --rows. Not the other one, which takes half of a computer with 16 cores.
USUAL = [row for row in ROWS if row != 'shares-eight']
# What a machine is asked instead: `cached-queries`, which it answers alone, so that nothing but its
# own work fills its time. 35 rows are what one segment holds. At full load over HTTP/1.1 on Hyper-V
# they filled 93 % of a processor, but 1 row 55 % and 100 rows (three segments) 67 %, with the
# machine asleep until the next request came: what kept these up is outside of it.
ROWS_OF_A_SEGMENT = 35
CACHED = 'cached-queries'
ALONE = CACHED, 'json', 'plaintext'  # what a machine answers without a database


def on_a_machine(scenario=CACHED, connections=TO_FILL_A_MACHINE, count=ROWS_OF_A_SEGMENT):
    """The rows of a machine; other values than these are for a trial (--scenario)."""
    rows = ' of %d rows' % count if scenario == CACHED else ''
    others = ', {:,} connections'.format(connections) if connections != TO_FILL_A_MACHINE else ''
    return {name: Row(suite_rows.ROWS[scenario], '--server-cpu', SHARES,
                      *(['--count', str(count)] if rows else []), on=on,
                      title='%%s%s at %s %%%s%s' % (rows, SHARES, more, others),
                      connections=connections, fills=True,
                      seconds=suite_rows.seconds_to_try(connections))
            for name, on, more in (('shares', 1, ''), ('shares-four', 4, ', 4 processors'),
                                   ('shares-eight', 8, ', 8 processors'))}


ON_A_MACHINE = on_a_machine()


def trial_of(said):
    """What a machine's shares are tried with instead of the usual, as the options say it; empty:
    the usual. Raises suite.Cannot for what is not possible, before anything starts."""
    out = {name: its for name in ('scenario', 'connections', 'count')
           if (its := getattr(said, name)) is not None}
    if out and not said.hyperv and not said.machine:
        raise suite.Cannot('--%s is for the shares of a machine alone (--hyperv or --machine)' %
                           next(iter(out)))
    if out.get('scenario', CACHED) not in ALONE:
        raise suite.Cannot('--scenario takes one that a machine answers without a database: ' +
                           ', '.join(ALONE))
    if not 1 <= out.get('connections', 1) <= MOST_CONNECTIONS:
        raise suite.Cannot('--connections takes 1 to {:,}'.format(MOST_CONNECTIONS))
    if not 1 <= out.get('count', 1) <= 500:
        raise suite.Cannot('--count takes 1 to 500')
    if 'count' in out and out.get('scenario', CACHED) != CACHED:
        raise suite.Cannot('--count is for %s alone' % CACHED)
    return out


def keep_trials_apart(folder, trial):
    """Raises suite.Cannot when the folder has a machine's cells that were tried with something
    else: their rows have the same names, and the page would say the wrong thing of them."""
    for name in suite.MACHINES:
        cells = suite.read_json(cells_file(folder, name, True))
        if cells and cells.get(TRIAL, {}) != trial:
            raise suite.Cannot('%s has shares of a machine that were tried with other --scenario, '
                               '--connections or --count: name another folder' % folder)


def row_of(server, row):
    """What this server is asked for in the row of this name."""
    return (server in suite.MACHINES and ON_A_MACHINE.get(row)) or ROWS[row]


def cells_of(server, rows, ways, processors):
    """[(row, way, what is asked, why it cannot be)] of a server with so many processors for it at
    most; the last one is empty when it can. What no server has in a row is not among them."""
    out = []
    for row in ROWS:
        its = row_of(server, row)
        for way in ways if row in rows else ():
            if way in its.ways:
                why = suite.not_there(server, its.asked, way, its.on)
                if processors < its.on:
                    why = 'the server is to have %d processors, and there are %d for it here' % (
                        its.on, processors)
                out.append((row, way, its, why))
    return out


def list_text(servers, rows, ways, processors):
    """All rows, and how many cells a run of these asks."""
    every = [why for name in servers for *_, why in cells_of(name, rows, ways, processors)]
    return '\n'.join([
        *('%-22s %s' % (name, row_of(servers[0], name).title) for name in ROWS), '',
        'Cells that these options ask: %d; that cannot be asked: %d (%s; %d of %d rows; %s).' % (
            every.count(''), len(every) - every.count(''), ', '.join(servers), len(rows),
            len(ROWS), ', '.join(ways))])


def take_windows():
    """suite.take_windows(), and the rows as they can be there."""
    suite.take_windows()
    for row in ROWS.values():
        row.asked = suite_rows.on_windows(row.asked)


NOT_CROSSED = textwrap.wrap(
    'Not tried together, since that would take hours: a share of the processors with other calls '
    'than `me`; many connections, many requests at once, or 2 processors with '
    'other calls than `browse`. Shares of 4 processors are asked of a machine alone, and those of '
    '8 only by `--rows shares-eight`.', 96, break_on_hyphens=False)


def fault_of(file, shares, stores=True, seen=True):
    """Why the numbers in a file of the load tool are not all there or not right; empty: they
    are. `stores` and `seen` are as in fault_in()."""
    loads = file['loads']
    if shares and [load['asked'].get('server_cpu') for load in loads] != list(suite_page.SHARES):
        return 'not each share was measured'
    moves = share_cell.most_moved(loads)
    return '; '.join(dict.fromkeys(filter(None, (
        fault_in(load, stores, seen, moves) for load in loads))))


def fault_in(load, stores=True, seen=True, moves=0):
    """The same of one load. `stores`: its requests ask PostgreSQL. `seen`: the server is a program
    that the load tool can look at. A machine says itself how much it computed, and nothing of its
    memory. `moves` is as in missed_by()."""
    needed = ['server_share', *(['server_memory'] if seen else []),
              *(['databases_share'] if stores else [])]
    if load['missing'].startswith(suite_page.NOT_REACHED):
        return ''  # share_cell.limits_text() tells it
    if why := compare.not_all_open(load) or suite.ended_or_wrong(load) or load['missing']:
        return why
    found = [doubt for doubt in load['doubts'] if doubt.startswith(FAULTS)]
    if load['failed'] or found:
        return '; '.join(found or load['doubts']) or 'a failure without a reason'
    if not load['runs']:
        return 'no run ended'
    if why := compare.nothing_answered(load):
        return why
    for run in load['runs']:
        if any(compare.within(run['latency'], place) is None for place in (500, 900, 990)):
            return 'no P50, P90 and P99'
        for what in needed:
            if run.get(what) is None:
                return 'the load tool does not say: ' + what.replace('_', ' ')
        if run['unanswered']:  # a limit of the server's when whole connections had none
            silent = re.search(r'^[\d,]+ of the [\d,]+ connections never had an answer',
                               load.get('report', ''), re.MULTILINE)
            return silent.group() if silent else '%s of %s requests never had an answer' % (
                '{:,}'.format(run['unanswered']), '{:,}'.format(run['asked']))
    return missed_by(load, moves)


def missed_by(load, moves=0):
    """What a load was asked for and what it measured, when these are not the same; else empty. It
    is so too when the share, which `moves` so far by itself (share_cell.most_moved()), explains the
    difference: such a cell is open."""
    asked, run, doubts = load['asked'], load['runs'][0], load['doubts']
    out = []
    if suite_page.OFF_ITS_SHARE in doubts and not share_cell.missed_by_chance(load, moves):
        out.append('%d %% was asked for and %s measured' % (
            asked['server_cpu'], compare.share_text(run['server_share'])))
        if moves:
            out[-1] += ' (in %d s; the share moves by up to %s points from one second to the ' \
                       'next)' % (asked['seconds'], share_cell.points(moves))
    if suite_page.NOT_HELD in doubts:
        out.append('%s%s requests a second were asked for and %s answered' % (
            # The file leaves the share out when none was asked for.
            'at %d %% ' % asked['server_cpu'] if asked.get('server_cpu') and not out else '',
            compare.rate_text(asked['rate']),
            compare.rate_text(run['done_in_time'] / asked['seconds'])))
    if out and TOOL_WAITED in doubts:
        out.append('other programs ran on the load tool\'s processors')
    if out and compare.STOOD in doubts:
        out.append('the load tool itself stood still')
    return ', '.join(out)


def why_none(name):
    """What the load tool complained of, by the file with all that it said."""
    with open(name, encoding='utf-8', errors='replace') as f:
        lines = re.sub(r'\d+\.\d+\.\d+\.\d+:\d+', 'it', f.read()).splitlines()  # equals are one so
    return next((line[len('load: '):] for line in lines if line.startswith('load: ')),
                lines[-1] if lines else 'the load tool said nothing')


def lanes(there, alone=False, elsewhere=False):
    """For each server that runs beside the others: two processors of its own, the second one the
    load tool's too; and those of all databases. One that runs `alone` has all but the last two, and
    these too when the databases are `elsewhere`, in a machine of their own."""
    if len(there) < 4:
        raise suite.Cannot('this shell may use %d cores, and it takes 4' % len(there))
    if alone:
        return [there if elsewhere else there[:-2]], there[-2:]
    many = min(len(suite.SERVERS), (len(there) - 2) // 2)
    return [there[2 * i:2 * i + 2] for i in range(many)], there[2 * many:]


class Lane:
    """What a server's processors are for a start on `on` of them (as suite.Division). The load tool
    has `most` of those behind the server's; where none are left, the server's second one is its
    too."""

    def __init__(self, own, stores, on, most=MOST_THREADS):
        self.server, self.databases = own[:on], stores
        self.tool = (own[on:] or own[1:])[:most]


def look_at_threads(many, machine, rows, own):
    """Raises suite.Cannot when --tool-threads cannot be so many, before anything starts. `own` are
    the processors of a machine and the load tool, one of each core."""
    if many is None:
        return
    if not machine:
        raise suite.Cannot('--tool-threads is for a machine alone (--hyperv or --machine): a '
                           'program is asked by one thread')
    if many < 1:
        raise suite.Cannot('--tool-threads takes 1 or more')
    on, row = max(((ON_A_MACHINE[row].on, row) for row in rows if row in ON_A_MACHINE),
                  default=(0, ''))
    if len(own) < on + many:
        raise suite.Cannot(
            '%s has %d of the processors, and with %d threads of the load tool, each on a core of '
            'its own, that is %d: this shell has %d for them (taskset says which it may use)' % (
                row, on, many, on + many, len(own)))


def bench_of(name):
    """A folder for database.py that no other program waits for, beside the usual one: the same
    programs, and a cluster of its own."""
    root = database.folder()
    own = os.path.join(root, 'check-' + name)
    os.makedirs(own, exist_ok=True)
    if os.path.isdir(os.path.join(root, 'debs')):  # else the system's are for all
        with contextlib.suppress(FileExistsError):
            os.symlink(os.path.join(root, 'debs'), os.path.join(own, 'debs'))
    return own


def cells_file(folder, name, windows):
    """One folder can have both systems."""
    return os.path.join(folder, 'cells-%s%s.json' % ('windows-' if windows else '', name))


class Part:
    """One server's cells, in a process of its own: it binds itself to processors, and the
    databases' folder is in its environment. `placed` has the program's path when it is another one
    than programs.py says. When no other server runs on Windows meanwhile, it is `alone`: its shares
    are then tried at normal priority, in a start of their own, and with `normal` all cells are.
    `threads` are the load tool's when somebody chose them."""

    def __init__(self, folder, name, placed, own, stores, alone=False, threads=None, normal=False):
        self.folder, self.name, self.own, self.stores = folder, name, own, stores
        self.alone, self.threads, self.normal = alone, threads, normal
        self.made = suite.Suite(folder, Lane(own, stores, 1), [name], [], 1, placed, [])
        self.file = cells_file(folder, name, self.made.on_windows)
        self.cells = suite.read_json(self.file) or {}

    def note(self, row, way, why):
        self.cells['%s %s' % (row, way)] = why
        suite.keep_json(self.file, self.cells)

    def cell(self, shop, row, way):
        """Why it does not work, or share_cell.text_of() when it does; empty: it is ok."""
        base = os.path.join(self.folder, '%s%s-%s-%s' % (
            'windows-' if self.made.on_windows else '', self.name, row, way))
        its = row_of(self.name, row)
        look = {'stores': its.asked.stores, 'seen': self.name not in suite.MACHINES}
        for beside in (AGAIN, MOVED, TOOK, EVENLY, OF_EACH_CORE):
            self.cells.pop(beside % (row, way), None)
        suite.remove(*(base + '-again' + end for end in ('.json', '.txt')))  # an earlier check's
        try:
            file = self.ask(shop, its, way, base, suite_page.SHARES)
        except Hung as why:
            return str(why)
        except (readable.Unreadable, NoResult) as why:
            file, first = {'loads': []}, str(why)
        else:
            first = fault_of(file, its.shares, **look)
            self.note_connections(row, way, its, file)
        if not first or shop.server.poll() is not None:
            return first or share_cell.text_of(file['loads'])
        # Other programs can hide a rate, or change what the server does for a request. So a share
        # that is not right is looked for once more, and a rate that was not held is asked again.
        # A server that still compiles its code is another one from look to look: for .NET the same
        # rate took half as much after half a minute. So it is warmed up first, as suite.py does.
        right, left = {}, []
        if its.shares:
            right = {load['asked']['server_cpu']: load for load in file['loads']
                     if not fault_in(load, **look)}
            left = [share for share in suite_page.SHARES if share not in right]
        elif not any(suite_page.NOT_HELD in load['doubts'] for load in file['loads']):
            return first
        try:
            if its.shares:
                self.warm(shop, its, way, base + '-warm-up')
                its = its.lasting(SECOND_TRY, SECOND_TRY_AT_MOST)
            again = self.ask(shop, its, way, base + '-again', left)
        except (Hung, readable.Unreadable, NoResult):
            return first
        if its.shares:
            self.cells[AGAIN % (row, way)] = share_cell.tries_text(file['loads'], again['loads'])
            right.update((load['asked']['server_cpu'], load) for load in again['loads'])
            again['loads'] = [right[share] for share in sorted(right)]
            self.cells[MOVED % (row, way)] = share_cell.moved(again['loads'])
            self.note_connections(row, way, its, again)
        return fault_of(again, its.shares, **look) or share_cell.text_of(again['loads'])

    def note_connections(self, row, way, its, file):
        """Beside the cell: the shares that took more of them than the row has, and how evenly the
        cores of a machine had them."""
        if its.shares and (lines := evenly.lines_of(file['loads'], way)):
            self.cells[EVENLY % (row, way)] = lines
        ran = [load['asked'] for load in file['loads'] if its.shares and load['runs']]
        took = ['%d %% with %d' % (asked['server_cpu'], asked['connections']) for asked in ran
                if asked['connections'] > its.connections]
        if took:
            self.cells[TOOK % (row, way)] = ', '.join(took)

    def warm(self, shop, its, way, base):
        """Full load until the server no longer gets faster (warming.py): 40 s, for .NET some 90 on
        one processor. BASE.txt has the last piece."""
        full = its.full()

        def piece():
            load = self.ask(shop, full, way, base, ())['loads'][0]
            if not load['runs']:
                raise NoResult('no run ended while it warmed up')
            return (load['runs'][0]['done_in_time'] / full.seconds, TOOL_WAITED in load['doubts'])
        try:
            self.made.until_warm(piece)
        finally:
            suite.remove(base + '.json')

    def ask(self, shop, its, way, base, shares):
        """What the load tool found, of these shares alone in a row that has some. BASE.txt gets
        what it says."""
        suite.remove(base + '.json')
        patience = its.patience(way, len(shares), self.name in suite.MACHINES)
        threads = len(self.made.division.tool) if its.fills else 1
        # QEMU's network lets one connection wait at a port. The others come a second later, when
        # Windows asks again: that second is not to be the one that is measured.
        settles = 2 if self.name == suite.MACHINES[1] else 0
        with open(base + '.txt', 'w', encoding='utf-8') as said:
            try:
                self.made.call_load(shop, way, said, [
                    *(','.join(map(str, shares)) if word == SHARES else word
                      for word in its.options),
                    '--runs', '1', '--threads', str(threads), '--warm-up', str(settles),
                    '--seconds', str(its.seconds), '--built-elsewhere',
                    '--result', base + '.json'], patience)
            except subprocess.TimeoutExpired:
                raise Hung('the load tool did not end within %d s' % patience) from None
        if not os.path.exists(base + '.json'):
            raise NoResult(why_none(base + '.txt'))
        file = readable.read(base + '.json')
        if self.threads and its.fills:
            share_cell.name_the_tool(file['loads'], threads, file['server']['processors'])
        return file

    def start(self, on, normal, cells):
        """One start of the server, at `normal` priority of Windows or a low one, and these cells;
        those are left that it ended before."""
        suite.on_windows.beside.at_normal_priority = normal
        self.made.division = Lane(self.own, self.stores, on, self.threads or MOST_THREADS)
        self.made.take(row_of(self.name, cells[0][0]).asked)
        asked, server = list(cells), None
        try:
            with self.made.running(self.name) as shop:
                server = shop.server
                self.answer(shop, cells)
        finally:  # a machine says it at its end
            if said := getattr(server, 'of_each_core', None):
                for each in asked[:len(asked) - len(cells)]:
                    self.cells[OF_EACH_CORE % each] = said
                suite.keep_json(self.file, self.cells)

    def answer(self, shop, cells):
        """These cells by this start, until one ends it."""
        while cells:
            row, way = cells.pop(0)
            try:
                why = self.cell(shop, row, way)
            except Exception as fault:  # the check's own: the other cells have their turn
                traceback.print_exc()  # into the part's file
                why = 'the check itself failed: ' + repr(fault)
            if shop.server.poll() is not None:
                self.note(row, way, 'the server ended: ' + (why or 'after its last answer'))
                return
            if share_cell.word_of(why) and self.made.strayed(shop):
                why = 'a thread of the server left its processors'
            self.note(row, way, why)

    def run(self, rows, ways):
        asked = {}  # what one start can answer: the same program on as many processors
        for row, way, its, why in cells_of(self.name, rows, ways, len(self.own)):
            if why:
                self.note(row, way, YET + why)
            else:
                asked.setdefault((its.on, its.asked.part, self.normal or self.alone and its.shares),
                                 []).append((row, way))
        ended_badly = in_use = None
        for (on, _, normal), left in asked.items():
            while left:
                many = len(left)
                try:
                    if in_use:  # by another program, for hours perhaps: no start would get it
                        raise in_use
                    self.start(on, normal, left)
                except Exception as why:  # of the server, its databases or this check
                    if not isinstance(why, (database.Missing, suite.Cannot)):  # these say all
                        traceback.print_exc()
                    if isinstance(why, suite.on_hyperv.InUse):
                        in_use = why
                    if len(left) < many:  # it had answered: the rest gets another start
                        ended_badly = why
                        continue
                    said = [*str(why).splitlines(), repr(why)]
                    for row, way in left:
                        self.note(row, way, 'it did not start: ' + said[0])
                    break
        if ended_badly:
            raise ended_badly  # the cells say nothing of it, and it may have left something running


def evenly_lines(cells, servers, rows, ways):
    """How evenly the cores of each machine computed; nothing when none said it."""
    out, drawn = [], False
    for name in servers:
        for row in rows:
            for way in ways:
                if its := cells[name].get(EVENLY % (row, way)):
                    out.append('%s, %s, %s:' % (suite_page.TITLES[name], row, way))
                    for line in its:
                        out += textwrap.wrap(line, 96, initial_indent='  ',
                                             subsequent_indent='    ')
                    drawn = drawn or way == evenly.BY_CHANCE
    return ['', *evenly.HEAD, *(evenly.DRAWN if drawn else ()), *out] if out else []


def cores_lines(cells, servers, rows, ways):
    """What each start of a machine said of its cores' part of the network, below the calls that it
    answered; nothing when none said any."""
    starts = {}
    for name in servers:
        for row in rows:
            for way in ways:
                if said := cells[name].get(OF_EACH_CORE % (row, way)):
                    starts.setdefault((name, *said), {}).setdefault(row, []).append(way)
    out = ['', 'What each machine said of its network: which channel each core has, and how many '
               'frames came', 'and went on it from its start to its end, by all these calls and '
               'their warm-ups together.'] if starts else []
    for (name, *said), its in starts.items():
        for indent, line in ('', '%s, %s:' % (suite_page.TITLES[name], '; '.join(
                '%s by %s' % (row, ', '.join(by)) for row, by in its.items()))), *(
                    ('  ', line) for line in said):
            out += textwrap.wrap(line, 96, initial_indent=indent, subsequent_indent=indent + '  ')
    return out


def table_of(cells, servers, rows, ways):
    """The page's lines, and whether it is a pass: no fault, no cell that was never tried, and not
    too many open shares of programs. `cells` is {server: {'ROW WAY': why not}}."""
    whys, count = [], dict.fromkeys(('ok', 'in part', 'open', 'faults', 'never tried'), 0)

    def text(name, row, way):
        if way not in row_of(name, row).ways:
            return '-'
        why = cells[name].get('%s %s' % (row, way))
        if not why:
            count['never tried' if why is None else 'ok'] += 1
            return '?' if why is None else 'ok'
        if (name, why) not in whys:
            whys.append((name, why))
        number = '%d)' % (whys.index((name, why)) + 1)
        if why.startswith(YET):
            return '-' + number
        word = share_cell.word_of(why)
        count['faults' if not word else 'open' if word == share_cell.OPEN else 'in part'] += 1
        return (word + ' ' + number).lstrip()

    # A machine's own row has its own name where no program stands beside it.
    first = next((name for name in servers if name not in suite.MACHINES), servers[0])
    lines = [[row_of(first, row).title, *(text(name, row, way) for name in servers for way in ways)]
             for row in rows]
    wide = max(len(line[0]) for line in lines)
    of_server = [[line[1 + i * len(ways):1 + (i + 1) * len(ways)] for line in lines]
                 for i in range(len(servers))]
    columns = [1 + max(5, *map(len, ways), *(len(cell) for line in its for cell in line))
               for its in of_server]
    out = ['WHAT WORKS: %d of %d cells are ok%s.' % (count['ok'], sum(count.values()), ''.join(
        ', %d %s' % (count[each], each) for each in list(count)[1:]
        if count[each] or each != 'never tried')),
           *WORDS, *NOT_CROSSED, '',
           ' ' * wide + ''.join(' |' + suite_page.TITLES[name].center(len(ways) * column)
                                for name, column in zip(servers, columns, strict=True)),
           ' ' * wide + ''.join(' |' + ''.join(way.rjust(column) for way in ways)
                                for column in columns)]
    for i, line in enumerate(lines):
        out.append(line[0].ljust(wide) + ''.join(
            ' |' + ''.join(cell.rjust(column) for cell in its[i])
            for its, column in zip(of_server, columns, strict=True)))
    if whys:
        out.append('')
        out += ['%d) %s: %s' % (i + 1, suite_page.TITLES[name], why)
                for i, (name, why) in enumerate(whys)]
    for words, sentence in suite_page.NOT_THE_SERVERS.items():
        if any(words in why and share_cell.word_of(why) for _, why in whys):
            out += ['', *textwrap.wrap(sentence, 96)]
    again, took = (['%s, %s, %s: %s' % (suite_page.TITLES[name], row, way, more) for name in servers
                    for row in rows for way in ways if (more := cells[name].get(note % (row, way)))]
                   for note in (AGAIN, TOOK))
    if took:
        out += ['', 'Shares that took more connections than the others: with fewer the server '
                    'waited for', 'the next request.', *took]
    if again:
        out += ['', 'Shares that were not right at first and were looked for again: all that was '
                    'measured, in', 'percent of the processors, and the seconds of each run.',
                *again]
    shares = {name: its for name in servers if (its := [
        ('%s, %s' % (row, way), len(suite_page.SHARES), cells[name].get(MOVED % (row, way)))
        for row in rows if row_of(name, row).shares for way in ways
        if not cells[name].get('%s %s' % (row, way), YET).startswith(YET)])}
    open_ones = 0
    if shares:
        moves, open_ones = share_cell.movement_lines(
            shares, suite_page.TITLES, [name for name in servers if name not in suite.MACHINES])
        out += ['', *moves]
    out += evenly_lines(cells, servers, rows, ways)
    out += cores_lines(cells, servers, rows, ways)
    if suite.MACHINES[0] in servers:
        out += ['', suite.on_hyperv.PLACED]
    if any(name in suite.MACHINES for name in servers):
        out += ['', *COUNTED]
    if suite.MACHINES[1] in servers:
        out += ['', *IN_WSL]
    return out, not count['faults'] and not count['never tried'] and (
        open_ones <= share_cell.MOST_OPEN)


def ask_again(said, servers, rows, ways):
    """The commands that ask the open cells of programs again, each server's in one. They have
    another folder, so that this page keeps what was measured, and no command asks until it hits."""
    out = []
    for name in servers:
        cells = suite.read_json(cells_file(said.folder, name, said.windows)) or {}
        those = [(row, way) for row in rows for way in ways
                 if share_cell.word_of(cells.get('%s %s' % (row, way), '')) == share_cell.OPEN]
        if those and name not in suite.MACHINES:
            out.append('python3 ' + shlex.join([
                os.path.relpath(__file__), os.path.relpath(said.folder) + '-again',
                '--servers', name, *(word for i, option in enumerate(('--rows', '--ways'))
                                     for word in (option, ','.join(dict.fromkeys(
                                         each[i] for each in those)))),
                *(['--windows'] if said.windows else []),
                *(['--databases', said.databases] if said.databases else []),
                *(word for each in said.program for word in ('--program', each))]))
    return ['', 'What is open can be asked again. The answer gets a page of its own, and stands '
                'beside this one:', *out] if out else []


def stale_of(servers, rows, elsewhere=()):
    """What has to be built anew before these rows of these servers are tried."""
    windows = suite.LOAD == suite.on_windows.LOAD
    needed = {(name, its.program): its for name in servers
              if name != suite.MACHINES[1]  # its command brings the image
              for its in (suite.program_of(name, ROWS[row].asked.scenario, windows)
                          for row in rows) if its.name not in elsewhere}
    return [why for why in [suite.not_built(suite.LOAD), *(
        suite.stale(name, its) for (name, _), its in needed.items())] if why]


def tables_of(folder, windows, machine=None, names=(), rows=(), ways=()):
    """A table for each system that the folder has or was asked for now, and whether all works in
    that one, of these servers, rows and ways alone when they are given (a row that was neither
    asked for nor tried before has no line then); with the name of a `machine`, whether all does in
    its column. A machine has one in Windows' table when it was tried, and is alone there when
    nothing else was."""
    out, good = [], False
    programs = [name for name in suite.SERVERS if name not in suite.MACHINES]
    for there in (False, True):
        cells = {name: suite.read_json(cells_file(folder, name, there)) or {}
                 for name in [*programs, *(suite.MACHINES if there else ())]}
        others = not machine or any(cells[name] for name in programs)
        servers = [name for name in cells
                   if cells[name] or name == machine or name in programs and others]
        if there != windows and not any(cells.values()):
            continue
        out += ['', 'ON WINDOWS', ''] if there else ['ON LINUX', '']
        shown = [row for row in ROWS if row in (rows or USUAL) or any(
            '%s %s' % (row, way) in cells[name] for name in servers for way in WAYS)]
        out += table_of(cells, servers, shown, list(WAYS))[0]
        if more := len(set(USUAL) - set(shown)):
            out += ['', 'There are %d more rows, which nobody asked for: --list names all.' % more]
        if there == windows:
            asked = names or ([machine] if machine else programs)
            good = table_of(cells, asked, rows or USUAL, ways or list(WAYS))[1]
            never = sum('%s %s' % (row, way) not in cells[name] for name in asked
                        for row in rows or USUAL for way in ways or WAYS
                        if way in row_of(name, row).ways)
            if never:
                out += ['', '%d cells that were asked for were NEVER TRIED (?), so this check is '
                            'no pass.' % never]
    return out, good


def words_of(said, name, i):
    """The command of one part."""
    return [sys.executable, os.path.abspath(__file__), said.folder, '--part', name, '--lane',
            str(i), '--ways', said.ways, '--rows', said.rows,
            *(['--windows'] if said.windows else []), *(['--hyperv'] if said.hyperv else []),
            *(['--machine', said.machine] if said.machine else []),
            *(['--alone'] if said.alone else []),
            *(['--normal-priority'] if said.normal_priority else []),
            *(['--tool-threads', str(said.tool_threads)] if said.tool_threads else []),
            *(word for option, its in trial_of(said).items()
              for word in ('--' + option, str(its))),
            *(word for each in said.program for word in ('--program', each))]


def at_once(own):
    """How many servers run beside each other: each has databases of its own."""
    return min(len(own), its.note['sets']) if (its := place.of()) else len(own)


def run_part(command, name, more):
    """Its exit status; what it says goes into the file `name`. A person also hears at once that it
    waits for another program."""
    with open(name, 'w', encoding='utf-8') as out, open(name, encoding='utf-8') as said:
        with subprocess.Popen(command, stdout=out, stderr=out, stdin=subprocess.DEVNULL,
                              env=database.environment_for(command[0], more),
                              preexec_fn=database.ends_with_us(signal.SIGTERM)) as part:
            while True:
                with contextlib.suppress(subprocess.TimeoutExpired):
                    part.wait(1)
                for line in said:
                    if line.startswith(database.WAITS):
                        print(line, end='', file=sys.stderr, flush=True)
                if part.returncode is not None:
                    return part.returncode


def try_once(said, cell, folder):
    """One start for one cell, into this folder: its exit status, and what it noted of the cell."""
    said.folder = folder
    name, row, way = cell
    status = run_part(words_of(said, name, 0), os.path.join(folder, 'part-%s.txt' % name),
                      {'VTR_BENCH': bench_of(name)})
    cells = suite.read_json(cells_file(folder, name, said.windows)) or {}
    return status, cells.get('%s %s' % (row, way))


def run_parts(said, servers, many):
    """All servers, as many beside each other as there are lanes."""
    free = list(range(many))

    def one(name):
        i = free.pop()
        try:
            out = os.path.join(said.folder, 'part-%s.txt' % name)
            began = time.monotonic()
            code = run_part(words_of(said, name, i), out, {'VTR_BENCH': bench_of(name)})
            print('%s: %.0f s%s' % (
                suite_page.TITLES[name], time.monotonic() - began, '' if code == 0 else
                ', and it broke off: ' + suite.last_line(out)), flush=True)
            return code == 0
        finally:
            free.append(i)
    with concurrent.futures.ThreadPoolExecutor(many) as together:
        return all(list(together.map(one, servers)))


def main():
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', metavar='FOLDER', nargs='?')
    parser.add_argument('--servers', default=','.join(suite.SERVERS))
    parser.add_argument('--ways', default=','.join(WAYS))
    parser.add_argument('--rows', default=','.join(USUAL))
    parser.add_argument('--windows', action='store_true',
                        help='the servers and the load tool are programs of Windows')
    machines = parser.add_mutually_exclusive_group()
    machines.add_argument('--hyperv', action='store_true',
                          help="vtr's shop as a machine on Hyper-V, and the load tool on Windows, "
                               'which may ask about its firewall when it comes to HTTP/3 '
                               '(leave h3 out of --ways, and it has no reason to)')
    machines.add_argument('--machine', metavar='COMMAND',
                          help='the same with a machine that this command starts in WSL, as '
                               'servers/vtr/image.py does')
    place.add_option(parser)
    parser.add_argument('--tool-threads', type=int, metavar='N',
                        help='of the load tool at the shares of a machine, each on a core of its '
                             'own (up to %d); when they are full, the page names the tool as the '
                             'limit, and that is no fault' % MOST_THREADS)
    trials = parser.add_argument_group(
        'for a trial', 'the shares of a machine with something else than usual, in a FOLDER of its '
                       'own')
    trials.add_argument('--scenario', metavar='NAME',
                        help='one of %s (the first)' % ', '.join(ALONE))
    trials.add_argument('--connections', type=int, metavar='N', help=str(TO_FILL_A_MACHINE))
    trials.add_argument('--count', type=int, metavar='N',
                        help='rows of %s (%d)' % (CACHED, ROWS_OF_A_SEGMENT))
    parser.add_argument('--list', action='store_true',
                        help='the rows, and how many cells a run with these options asks')
    parser.add_argument('--program', action='append', default=[], metavar='SERVER=PATH')
    again_and_again.add_options(parser)
    parser.add_argument('--part', help=argparse.SUPPRESS)
    parser.add_argument('--lane', type=int, help=argparse.SUPPRESS)
    parser.add_argument('--alone', action='store_true', help=argparse.SUPPRESS)
    said = parser.parse_args()
    machine = None
    if said.windows or said.hyperv or said.machine:
        said.windows = True
        take_windows()
    if said.hyperv and said.databases == 'vtr-test':
        raise suite.Cannot("vtr-test is the machine of vtr's shop here: the databases take another")
    if said.hyperv or said.machine:
        said.servers = machine = suite.take_machine(shlex.split(said.machine or ''))
    if not said.folder and not said.list:
        parser.error('the following arguments are required: FOLDER')
    trial = trial_of(said)
    ON_A_MACHINE.update(on_a_machine(**trial))
    if not said.list:
        said.folder = os.path.abspath(said.folder)
        keep_trials_apart(said.folder, trial)
    servers = suite.names_of(said.servers, suite.SERVERS, 'servers')
    ways, rows = (suite.names_of(said.ways, WAYS, 'ways'), suite.names_of(said.rows, ROWS, 'rows'))
    own, stores = lanes(suite.one_of_each_core(os.sched_getaffinity(0)), alone=machine,
                        # A part knows it from what started it.
                        elsewhere=place.of() or said.databases)
    if said.list:
        print(list_text(servers, rows, ways, len(own[0])))
        return 0
    look_at_threads(said.tool_threads, machine, rows, own[0])
    placed = suite.placed_by(said.program)
    if said.part:
        Part(said.folder, said.part, placed, own[said.lane], stores, said.alone,
             said.tool_threads, said.normal_priority).run(rows, ways)
        return 0
    again_and_again.look_at_priority(said, servers)
    cell = said.again is not None and again_and_again.the_cell(
        said.again, servers, cells_of(servers[0], rows, ways, len(own[0])))
    if why := stale_of(servers, rows, placed):
        raise suite.Cannot('\n  '.join(['this has to be mended first:', *why]))
    if shutil.disk_usage(suite.ROOT).free < suite.ROOM:
        raise suite.Cannot('there are less than 5 GB of room on the disk')
    os.makedirs(said.folder, exist_ok=True)
    began = time.monotonic()
    place.take(said.databases, windows=said.windows and not said.machine)
    said.alone = said.windows and min(at_once(own), len(servers)) == 1
    if cell:
        return 0 if again_and_again.run(said.folder, cell, said.again, functools.partial(
            try_once, said, cell)) else 1
    if trial:
        kept = cells_file(said.folder, machine, True)
        suite.keep_json(kept, {**(suite.read_json(kept) or {}), TRIAL: trial})
    whole = run_parts(said, servers, at_once(own))
    lines, good = tables_of(said.folder, said.windows, machine, servers, rows, ways)
    lines += ask_again(said, servers, rows, ways)
    if said.windows and not said.alone and any(ROWS[row].shares for row in rows):
        lines += ['', *SIDE_BY_SIDE]
    if its := place.of():
        lines += ['', its.text()]
    text = '\n'.join([*lines, '', 'This run took %.1f minutes.' % (
        (time.monotonic() - began) / 60)]) + '\n'
    with open(os.path.join(said.folder, 'page.txt'), 'w', encoding='utf-8') as f:
        f.write(text)
    print('\n%s\nThe page is in %s.' % (text, os.path.join(said.folder, 'page.txt')))
    return 0 if good and whole else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (suite.Cannot, database.Missing, readable.Unreadable) as why_not:
        print('suite_check: %s' % why_not, file=sys.stderr)
        sys.exit(2)
    except KeyboardInterrupt:
        print('\nsuite_check: ended by you. The same command begins again.', file=sys.stderr)
        sys.exit(130)
