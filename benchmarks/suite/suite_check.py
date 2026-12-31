#!/usr/bin/env python3
"""Tries everything that the suite can measure once, for a second or two each, and says in one table
what works. Its numbers mean nothing: it is for a busy computer, before anybody measures.

  suite_check.py FOLDER                                  # all of it, in a quarter of an hour or so
  suite_check.py FOLDER --servers tokio --ways h2,h3     # a part of it
  suite_check.py FOLDER --rows me,buy,connections        # some rows; --list says which there are
  suite_check.py FOLDER --windows                        # servers and load tool on Windows
  suite_check.py FOLDER --hyperv                         # vtr's shop as a machine on Hyper-V
  suite_check.py FOLDER --windows --databases vtr-databases
                                     # and PostgreSQL and memcached as another (machine/README.md);
                                     # it holds two sets of them, so two servers are tried at a time

--hyperv adds a column to the table for Windows. Such a machine says itself how much it computes.
How much memory it uses cannot be seen from outside, so its cells do not ask for that.

A cell works when the load tool got right answers alone, the database has the work that was
answered, P50, P90 and P99 are there, and so are the server's and the databases' processors and
memory. A set rate was held, and a share of the server's processors is the one that was asked for,
within 2.5 points at 25 % and 5 at 50 and 75 % (share_may_move() of load/steady_rate.hpp). What
misses is tried once more, since other programs can be in the way, and its text says what was asked
for and what was measured. Before a second look for a share the server gets full load until it no
longer becomes faster, since .NET compiles its code again for the first minute or two. Its run then
takes 4 seconds, or up to 20 when the server computes unevenly; the page says how many. A server
that only waited gets more connections, up to 512, and the page names them. On Windows the shares
are tried at normal priority when --servers has one name, and all else at a low one. A request that
got its answer late is no fault, and one that never got it is: the load tool waits for them after
the end, as long as answers come (load/README.md). What is there from an earlier run of the same
folder stays in the table, until it is tried again.

The servers run beside each other, each before databases of its own (folders check-SERVER in the
one of database.py, made once). It ends with 0 when every cell works that was asked for. What a
server is known not to have (suite.py, SERVERS) is no cell, and stands below the table with its
reason. A share that a server cannot use, since its processors or one of its threads are full
before, is a result: the cell is "ok 1)", and 1) says at how much the server was full. A cell that
was asked for and not tried (?) is no pass.
"""
import argparse
import concurrent.futures
import contextlib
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

import database
import readable
import suite  # which knows the folder of `place`
import place  # noqa: I001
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
MOST_THREADS = 3  # of the load tool, one on each of its processors
COUNTED = (  # the difference is measured in servers/vtr/README.md
    'A machine counts itself how busy its processors are, up to 14 points off from what its host',
    'counts, and its shares are of `cached-queries`, not of `me`: it answers these alone, without',
    'a database. So its shares are not to be compared with those of a program on Linux or Windows.')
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
# How often a second try misses by chance: by made-up servers whose share moves by 4.5 points from
# second to second (load_share_test.cpp: at 25 % 4, 10 and 12 in 100, and else 1 to 4).
UNEVEN = (' (its share moves by itself from second to second, so a run took %d s, and by chance '
          'alone still misses %s times in 100)')
AGAIN = '%s %s, looked for again'  # how long those runs were, beside the cell of the row and way
TOOK = '%s %s, connections'  # and with how many the server had its shares, when it took more
SIDE_BY_SIDE = (
    'The servers ran beside each other, at a low priority of Windows, which can keep one from a',
    'share. With one name in --servers it is alone, and its shares are tried at normal priority.')
# Seconds from one look to the next: the connections are made anew. When the first packet of one is
# lost, HTTP/3 has it after five.
BETWEEN, BETWEEN_H3 = 2, 6
# What the load tool doubts that is a fault and no busy computer.
FAULTS = ('connections ended with an error', 'the server broke a rule', 'at most ')
TOOL_WAITED = 'the tool stood in line'  # Windows does not say it of any program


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

    def patience(self, way, shares=len(suite_page.SHARES)):
        """The seconds after which the load tool hangs, that looks for so many shares."""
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
            'shares-four': Row(asked['me'], '--server-cpu', SHARES, ways=(), on=4,
                               title='%s at ' + SHARES + ' %, 4 processors')}


ROWS = rows_of(suite_rows.ROWS)
# What a machine is asked instead: `cached-queries`, which it answers alone, so that nothing but its
# own work fills its time. 35 rows are what one segment holds. At full load over HTTP/1.1 on Hyper-V
# they filled 93 % of a processor, but 1 row 55 % and 100 rows (three segments) 67 %, with the
# machine asleep until the next request came: what kept these up is outside of it.
ROWS_OF_A_SEGMENT = 35
ON_A_MACHINE = {name: Row(suite_rows.ROWS['cached-queries'], '--server-cpu', SHARES,
                          '--count', str(ROWS_OF_A_SEGMENT), on=on,
                          title='%%s of %d rows at %s %%%s' % (ROWS_OF_A_SEGMENT, SHARES, more),
                          connections=TO_FILL_A_MACHINE, fills=True)
                for name, on, more in (('shares', 1, ''), ('shares-four', 4, ', 4 processors'))}


def row_of(server, row):
    """What this server is asked for in the row of this name."""
    return (server in suite.MACHINES and ON_A_MACHINE.get(row)) or ROWS[row]


def take_windows():
    """suite.take_windows(), and the rows as they can be there."""
    suite.take_windows()
    for row in ROWS.values():
        row.asked = suite_rows.on_windows(row.asked)


NOT_CROSSED = textwrap.wrap(
    'Not tried together, since that would take hours: a share of the processors with other calls '
    'than `me`; many connections, many requests at once, or 2 processors with '
    'other calls than `browse`. Shares of 4 processors are asked of a machine alone.', 96)


def fault_of(file, shares, stores=True, seen=True):
    """Why the numbers in a file of the load tool are not all there or not right; empty: they
    are. `stores` and `seen` are as in fault_in()."""
    loads = file['loads']
    if shares and [load['asked'].get('server_cpu') for load in loads] != list(suite_page.SHARES):
        return 'not each share was measured'
    return '; '.join(dict.fromkeys(filter(None, (fault_in(load, stores, seen) for load in loads))))


def fault_in(load, stores=True, seen=True):
    """The same of one load. `stores`: its requests ask PostgreSQL. `seen`: the server is a program
    that the load tool can look at. A machine says itself how much it computed, and nothing of its
    memory."""
    needed = ['server_share', *(['server_memory'] if seen else []),
              *(['databases_share'] if stores else [])]
    if load['missing'].startswith(suite_page.NOT_REACHED):
        return ''  # limits_of() tells it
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
    return missed_by(load)


def limits_of(file):
    """'not reached: 50 and 75 %, at most 33.2 % of 4 processors, ...': the shares that the server
    cannot use; empty: it can use all."""
    shares = {}
    for load in file['loads']:
        if load['missing'].startswith(suite_page.NOT_REACHED):
            shares.setdefault(load['missing'][len(suite_page.NOT_REACHED):], []).append(
                str(load['asked']['server_cpu']))
    return suite_page.NOT_REACHED + '; '.join(
        '%s %%, %s' % (' and '.join(those), most) for most, those in shares.items()
    ) if shares else ''


def missed_by(load):
    """What a load was asked for and what it measured, when these are not the same; else empty."""
    asked, run, doubts = load['asked'], load['runs'][0], load['doubts']
    out = []
    if suite_page.OFF_ITS_SHARE in doubts:
        out.append('%d %% was asked for and %s measured' % (
            asked['server_cpu'], compare.share_text(run['server_share'])))
        if asked['seconds'] > SECOND_TRY:  # which the load tool chose
            out[-1] += UNEVEN % (asked['seconds'],
                                 'up to 12' if asked['server_cpu'] == 25 else 'up to 4')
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


def lanes(there, alone=False):
    """For each server that runs beside the others: two processors of its own, the second one the
    load tool's too; and those of all databases. One that runs `alone` has all but the last two."""
    if len(there) < 4:
        raise suite.Cannot('this shell may use %d cores, and it takes 4' % len(there))
    if alone:
        return [there[:-2]], there[-2:]
    many = min(len(suite.SERVERS), (len(there) - 2) // 2)
    return [there[2 * i:2 * i + 2] for i in range(many)], there[2 * many:]


class Lane:
    """What a server's processors are for a start on `on` of them (as suite.Division). The load tool
    has those behind the server's; where none are left, the server's second one is its too."""

    def __init__(self, own, stores, on):
        self.server, self.databases = own[:on], stores
        self.tool = (own[on:] or own[1:])[:MOST_THREADS]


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
    are then tried at normal priority, in a start of their own."""

    def __init__(self, folder, name, placed, own, stores, alone=False):
        self.folder, self.name, self.own, self.stores = folder, name, own, stores
        self.alone = alone
        self.made = suite.Suite(folder, Lane(own, stores, 1), [name], [], 1, placed, [])
        self.file = cells_file(folder, name, self.made.on_windows)
        self.cells = suite.read_json(self.file) or {}

    def note(self, row, way, why):
        self.cells['%s %s' % (row, way)] = why
        suite.keep_json(self.file, self.cells)

    def cell(self, shop, row, way):
        """Why it does not work, or limits_of() when it does; empty: it does and has none."""
        base = os.path.join(self.folder, '%s%s-%s-%s' % (
            'windows-' if self.made.on_windows else '', self.name, row, way))
        its = row_of(self.name, row)
        look = {'stores': its.asked.stores, 'seen': self.name not in suite.MACHINES}
        for beside in (AGAIN, TOOK):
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
            return first or limits_of(file)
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
            self.cells[AGAIN % (row, way)] = ', '.join(
                '%d %% for %d s' % (load['asked']['server_cpu'], load['asked']['seconds'])
                for load in again['loads'] if load['runs'])
            right.update((load['asked']['server_cpu'], load) for load in again['loads'])
            again['loads'] = [right[share] for share in sorted(right)]
            self.note_connections(row, way, its, again)
        return fault_of(again, its.shares, **look) or limits_of(again)

    def note_connections(self, row, way, its, file):
        """Beside the cell: the shares that took more of them than the row has."""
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
        patience = its.patience(way, len(shares))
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
        return readable.read(base + '.json')

    def start(self, on, normal, cells):
        """One start of the server, at `normal` priority of Windows or a low one, and these cells;
        those are left that it ended before."""
        suite.on_windows.beside.at_normal_priority = normal
        self.made.division = Lane(self.own, self.stores, on)
        self.made.take(row_of(self.name, cells[0][0]).asked)
        with self.made.running(self.name) as shop:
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
                if (not why or why.startswith(suite_page.NOT_REACHED)) and self.made.strayed(shop):
                    why = 'a thread of the server left its processors'
                self.note(row, way, why)

    def run(self, rows, ways):
        asked = {}  # what one start can answer: the same program on as many processors
        for row in ROWS:
            for way in ways if row in rows else ():
                its = row_of(self.name, row)
                if way not in its.ways:
                    continue
                why = suite.not_there(self.name, its.asked, way, its.on)
                if len(self.own) < its.on:
                    why = 'the server is to have %d processors, and there are %d for it here' % (
                        its.on, len(self.own))
                if why:
                    self.note(row, way, YET + why)
                else:
                    asked.setdefault((its.on, its.asked.part, self.alone and its.shares),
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


def table_of(cells, servers, rows, ways):
    """The page's lines, and whether all works. `cells` is {server: {'ROW WAY': why not}}."""
    whys = []

    def text(name, row, way):
        if way not in row_of(name, row).ways:
            return '-'
        why = cells[name].get('%s %s' % (row, way))
        if not why:
            return '?' if why is None else 'ok'
        if (name, why) not in whys:
            whys.append((name, why))
        before = ('-' if why.startswith(YET) else 'ok ' if why.startswith(suite_page.NOT_REACHED)
                  else '')
        return '%s%d)' % (before, whys.index((name, why)) + 1)

    # A machine's own row has its own name where no program stands beside it.
    first = next((name for name in servers if name not in suite.MACHINES), servers[0])
    lines = [[row_of(first, row).title, *(text(name, row, way) for name in servers for way in ways)]
             for row in rows]
    each = [cell for line in lines for cell in line[1:] if not cell.startswith('-')]
    wide = max(len(line[0]) for line in lines)
    column = max(5, *map(len, ways)) + 1
    group = len(ways) * column
    out = ['WHAT WORKS: %d of %d cells. ok: right answers alone, the database has the work, and '
           'P50, P90, P99,' % (sum(cell.startswith('ok') for cell in each), len(each)),
           'processors and memory are there. ?: not tried yet. -: no cell. The numbers themselves '
           'mean nothing.', *NOT_CROSSED, '',
           ' ' * wide + ''.join(' |' + suite_page.TITLES[name].center(group) for name in servers),
           ' ' * wide + ''.join(' |' + ''.join(way.rjust(column) for way in ways)
                                for _ in servers)]
    for line in lines:
        out.append(line[0].ljust(wide) + ''.join(
            ' |' + ''.join(cell.rjust(column)
                           for cell in line[1 + i * len(ways):1 + (i + 1) * len(ways)])
            for i in range(len(servers))))
    if whys:
        out.append('')
        out += ['%d) %s: %s' % (i + 1, suite_page.TITLES[name], why)
                for i, (name, why) in enumerate(whys)]
    again, took = (['%s, %s, %s: %s' % (suite_page.TITLES[name], row, way, more) for name in servers
                    for row in rows for way in ways if (more := cells[name].get(note % (row, way)))]
                   for note in (AGAIN, TOOK))
    if took:
        out += ['', 'Shares that took more connections than the others: with fewer the server '
                    'waited for', 'the next request.', *took]
    if again:
        out += ['', 'Shares that missed at first, and how long the second run at each was. The '
                    'more the', 'share moves from second to second, the longer:', *again]
    if suite.MACHINES[0] in servers:
        out += ['', suite.on_hyperv.PLACED, *([] if place.of() else [suite.on_hyperv.IN_WSL])]
    if any(name in suite.MACHINES for name in servers):
        out += ['', *COUNTED]
    if suite.MACHINES[1] in servers:
        out += ['', *IN_WSL]
    return out, all(cell.startswith('ok') for cell in each)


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
        shown = [row for row in ROWS if not rows or row in rows or any(
            '%s %s' % (row, way) in cells[name] for name in servers for way in WAYS)]
        out += table_of(cells, servers, shown, list(WAYS))[0]
        if len(shown) < len(ROWS):
            out += ['', 'There are %d more rows, which nobody asked for: --list names all.' % (
                len(ROWS) - len(shown))]
        if there == windows:
            asked = names or ([machine] if machine else programs)
            good = table_of(cells, asked, rows or list(ROWS), ways or list(WAYS))[1]
            never = sum('%s %s' % (row, way) not in cells[name] for name in asked
                        for row in rows or ROWS for way in ways or WAYS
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
            *(word for each in said.program for word in ('--program', each))]


def at_once(own):
    """How many servers run beside each other: each has databases of its own."""
    return min(len(own), its.note['sets']) if (its := place.of()) else len(own)


def run_part(command, name, more):
    """Its exit status; what it says goes into the file `name`. A person also hears at once that it
    waits for another program."""
    with open(name, 'w', encoding='utf-8') as out, open(name, encoding='utf-8') as said:
        with subprocess.Popen(command, stdout=out, stderr=out, stdin=subprocess.DEVNULL,
                              env={**os.environ, **more},
                              preexec_fn=database.ends_with_us(signal.SIGTERM)) as part:
            while True:
                with contextlib.suppress(subprocess.TimeoutExpired):
                    part.wait(1)
                for line in said:
                    if line.startswith(database.WAITS):
                        print(line, end='', file=sys.stderr, flush=True)
                if part.returncode is not None:
                    return part.returncode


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
    parser.add_argument('folder', metavar='FOLDER')
    parser.add_argument('--servers', default=','.join(suite.SERVERS))
    parser.add_argument('--ways', default=','.join(WAYS))
    parser.add_argument('--rows', default=','.join(ROWS))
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
    parser.add_argument('--list', action='store_true')
    parser.add_argument('--program', action='append', default=[], metavar='SERVER=PATH')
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
    if said.list:
        print('\n'.join('%-22s %s' % (name, row.title) for name, row in ROWS.items()))
        return 0
    said.folder = os.path.abspath(said.folder)
    servers = suite.names_of(said.servers, suite.SERVERS, 'servers')
    ways, rows = (suite.names_of(said.ways, WAYS, 'ways'), suite.names_of(said.rows, ROWS, 'rows'))
    own, stores = lanes(suite.one_of_each_core(os.sched_getaffinity(0)), alone=machine)
    placed = suite.placed_by(said.program)
    if said.part:
        Part(said.folder, said.part, placed, own[said.lane], stores, said.alone).run(rows, ways)
        return 0
    if why := stale_of(servers, rows, placed):
        raise suite.Cannot('\n  '.join(['this has to be mended first:', *why]))
    if shutil.disk_usage(suite.ROOT).free < suite.ROOM:
        raise suite.Cannot('there are less than 5 GB of room on the disk')
    os.makedirs(said.folder, exist_ok=True)
    began = time.monotonic()
    place.take(said.databases, windows=said.windows and not said.machine)
    said.alone = said.windows and min(at_once(own), len(servers)) == 1
    whole = run_parts(said, servers, at_once(own))
    lines, good = tables_of(said.folder, said.windows, machine, servers, rows, ways)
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
